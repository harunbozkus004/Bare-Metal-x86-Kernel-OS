// sh - the x86 OS shell.
//
//   cmd args...            run /bin/cmd (or a path) and wait for it
//   a | b | c              pipelines (kernel pipes)
//   cmd < in > out >> log  redirection
//   cmd &                  run in the background
//   cd, pwd, exit, help, clear, jobs, wait, source/.   built-ins
//   $?                     exit status of the last command
//   sh script.sh           run a script;  sh -c "cmd"  run one command
#include "libc.h"

namespace {

constexpr int MAX_TOKENS = 64;
constexpr int MAX_STAGES = 8;
constexpr int MAX_JOBS = 16;

int last_status = 0;
int jobs[MAX_JOBS];
int job_count = 0;

struct Stage {
    const char* argv[MAX_TOKENS + 1];
    int argc = 0;
    const char* in = nullptr;
    const char* out = nullptr;
    bool append = false;
};

// Split a command line into tokens (one command list element: no ; && ||).  Handles '...' and "..." quoting,
// backslash escapes, the operators | < > >> & and $? expansion.
int tokenize(const char* line, char* storage, const char** tokens) {
    int n = 0;
    char* out = storage;
    const char* p = line;
    while (*p && n < MAX_TOKENS) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#') break;
        tokens[n++] = out;
        if (*p == '|' || *p == '<' || *p == '&') {
            *out++ = *p++;
            *out++ = 0;
            continue;
        }
        if (*p == '>') {
            *out++ = *p++;
            if (*p == '>') *out++ = *p++;
            *out++ = 0;
            continue;
        }
        char quote = 0;
        while (*p) {
            if (quote) {
                if (*p == quote) {
                    quote = 0;
                    p++;
                    continue;
                }
            } else {
                if (*p == ' ' || *p == '\t' || *p == '|' || *p == '<' || *p == '>' || *p == '&') break;
                if (*p == '\'' || *p == '"') {
                    quote = *p++;
                    continue;
                }
                if (*p == '\\' && p[1]) {
                    p++;
                    *out++ = *p++;
                    continue;
                }
            }
            if (*p == '$' && p[1] == '?' && quote != '\'') {
                out += snprintf(out, 12, "%d", last_status);
                p += 2;
                continue;
            }
            *out++ = *p++;
        }
        *out++ = 0;
    }
    return n;
}

const char* describe_status(int status) {
    switch (status) {
    case 128 + 9: return "Killed";
    case 128 + 11: return "Segmentation fault";
    case 128 + 8: return "Floating point exception";
    case 128 + 4: return "Illegal instruction";
    case 130: return "Interrupted";
    default: return nullptr;
    }
}

void reap_background() {
    int status;
    for (int i = 0; i < job_count;) {
        int r = waitpid(jobs[i], &status, WNOHANG);
        if (r > 0 || r == -ECHILD) {
            if (r > 0) printf("[%d] done (status %d)\n", jobs[i], status);
            jobs[i] = jobs[--job_count];
        } else {
            i++;
        }
    }
}

int run_script(const char* path);

bool builtin(Stage& s) {
    const char* cmd = s.argv[0];
    if (!strcmp(cmd, "cd")) {
        const char* dir = s.argc > 1 ? s.argv[1] : "/";
        int r = chdir(dir);
        if (r < 0) dprintf(2, "cd: %s: %s\n", dir, strerror(r));
        last_status = r < 0;
    } else if (!strcmp(cmd, "pwd")) {
        char cwd[256];
        getcwd(cwd, sizeof(cwd));
        puts(cwd);
        last_status = 0;
    } else if (!strcmp(cmd, "exit")) {
        exit(s.argc > 1 ? atoi(s.argv[1]) : last_status);
    } else if (!strcmp(cmd, "clear")) {
        printf("\x1b[2J\x1b[H");
    } else if (!strcmp(cmd, "jobs")) {
        for (int i = 0; i < job_count; i++) printf("[%d] running\n", jobs[i]);
    } else if (!strcmp(cmd, "wait")) {
        int status;
        while (job_count) {
            int pid = jobs[--job_count];
            if (waitpid(pid, &status) > 0) printf("[%d] done (status %d)\n", pid, status);
        }
    } else if (!strcmp(cmd, "source") || !strcmp(cmd, ".")) {
        if (s.argc < 2) dprintf(2, "usage: source <file>\n");
        else last_status = run_script(s.argv[1]);
    } else if (!strcmp(cmd, "help")) {
        printf(ANSI_BOLD "Built-ins:" ANSI_RESET " cd pwd exit clear jobs wait source help\n");
        printf(ANSI_BOLD "Syntax:" ANSI_RESET "    a | b, < in, > out, >> out, cmd &, a; b, a && b, a || b,\n"
               "           $?, 'quotes', # comments\n");
        printf(ANSI_BOLD "Programs in /bin:" ANSI_RESET "\n ");
        int fd = open("/bin", O_RDONLY | O_DIRECTORY);
        DirEntry e;
        int col = 0;
        while (fd >= 0 && readdir(fd, &e) == 1) {
            if (e.name[0] == '.') continue;
            printf(" %-12s", e.name);
            if (++col % 6 == 0) printf("\n ");
        }
        printf("\n");
        if (fd >= 0) close(fd);
    } else {
        return false;
    }
    return true;
}

void execute(char* line, bool background = false) {
    char storage[1024];
    const char* tok[MAX_TOKENS];
    int n = tokenize(line, storage, tok);
    if (n == 0) return;

    Stage stages[MAX_STAGES];
    int nstages = 1;
    for (int i = 0; i < n; i++) {
        Stage& s = stages[nstages - 1];
        if (!strcmp(tok[i], "|")) {
            if (s.argc == 0 || nstages == MAX_STAGES) {
                dprintf(2, "sh: syntax error near '|'\n");
                return;
            }
            nstages++;
        } else if (!strcmp(tok[i], "<") || !strcmp(tok[i], ">") || !strcmp(tok[i], ">>")) {
            if (i + 1 >= n) {
                dprintf(2, "sh: missing file name after '%s'\n", tok[i]);
                return;
            }
            if (tok[i][0] == '<') s.in = tok[++i];
            else {
                s.append = tok[i][1] == '>';
                s.out = tok[++i];
            }
        } else if (!strcmp(tok[i], "&")) {
            background = true;
        } else {
            s.argv[s.argc++] = tok[i];
        }
    }
    for (int i = 0; i < nstages; i++) {
        stages[i].argv[stages[i].argc] = nullptr;
        if (stages[i].argc == 0) {
            dprintf(2, "sh: empty command\n");
            return;
        }
    }
    if (nstages == 1 && !stages[0].in && !stages[0].out && builtin(stages[0])) return;

    int pids[MAX_STAGES];
    int spawned = 0;
    int prev_read = -1;
    for (int i = 0; i < nstages; i++) {
        Stage& s = stages[i];
        int fds[3] = {prev_read >= 0 ? prev_read : 0, 1, 2}; // stdin from the previous pipe
        int pipefd[2] = {-1, -1};
        int in_fd = -1, out_fd = -1;
        if (i + 1 < nstages) {
            if (pipe(pipefd) < 0) {
                dprintf(2, "sh: pipe failed\n");
                break;
            }
            fds[1] = pipefd[1];
        }
        if (s.in) {
            in_fd = open(s.in, O_RDONLY);
            if (in_fd < 0) dprintf(2, "sh: %s: %s\n", s.in, strerror(in_fd));
            else fds[0] = in_fd;
        }
        if (s.out) {
            out_fd = open(s.out, O_WRONLY | O_CREAT | (s.append ? O_APPEND : O_TRUNC));
            if (out_fd < 0) dprintf(2, "sh: %s: %s\n", s.out, strerror(out_fd));
            else fds[1] = out_fd;
        }
        int pid = (s.in && in_fd < 0) || (s.out && out_fd < 0) ? -1 : spawn(s.argv[0], s.argv, fds);
        if (pid < 0 && pid != -1) {
            if (pid == -ENOENT) dprintf(2, "sh: %s: command not found\n", s.argv[0]);
            else dprintf(2, "sh: %s: %s\n", s.argv[0], strerror(pid));
        }
        if (pid > 0) pids[spawned++] = pid;
        // Drop the shell's copies so readers see EOF.
        if (prev_read >= 0) close(prev_read);
        if (pipefd[1] >= 0) close(pipefd[1]);
        if (in_fd >= 0) close(in_fd);
        if (out_fd >= 0) close(out_fd);
        prev_read = pipefd[0];
    }
    if (prev_read >= 0) close(prev_read);
    if (spawned == 0) {
        last_status = 127;
        return;
    }
    if (background) {
        for (int i = 0; i < spawned; i++) {
            if (job_count < MAX_JOBS) jobs[job_count++] = pids[i];
            printf("[%d]\n", pids[i]);
        }
        return;
    }
    set_foreground(pids[spawned - 1]);
    for (int i = 0; i < spawned; i++) {
        int status = 0;
        waitpid(pids[i], &status);
        if (i == spawned - 1) last_status = status;
    }
    set_foreground(0);
    if (const char* d = describe_status(last_status)) dprintf(2, "%s\n", d);
}

// Run a full line: commands separated by ';', '&&' and '||' (outside of
// quotes).  Each piece is tokenized only when it runs, so $? is current.
void run_line(char* line) {
    char* start = line;
    char quote = 0;
    enum { ALWAYS, IF_OK, IF_FAIL } cond = ALWAYS;
    for (char* p = line;; p++) {
        if (quote) {
            if (*p == quote) quote = 0;
            if (*p) continue;
        }
        if (*p == '\\' && p[1]) {
            p++;
            continue;
        }
        if (*p == '\'' || *p == '"') {
            quote = *p;
            continue;
        }
        bool end = !*p || *p == '#';
        bool semi = *p == ';';
        bool andand = p[0] == '&' && p[1] == '&';
        bool oror = p[0] == '|' && p[1] == '|';
        bool amp = p[0] == '&' && !andand;  // "a & b": run a in the background
        if (!(end || semi || andand || oror || amp)) continue;
        char saved = *p;
        *p = 0;
        bool run = cond == ALWAYS || (cond == IF_OK && last_status == 0) || (cond == IF_FAIL && last_status != 0);
        if (run) execute(start, amp);
        if (end || saved == 0) break;
        cond = semi || amp ? ALWAYS : andand ? IF_OK : IF_FAIL;
        if (andand || oror) p++;
        start = p + 1;
    }
}

int run_script(const char* path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        dprintf(2, "sh: %s: %s\n", path, strerror(fd));
        return 127;
    }
    char line[512];
    while (read_line(fd, line, sizeof(line)) >= 0) {
        if (line[0] == '#' && line[1] == '!') continue;
        run_line(line);
    }
    close(fd);
    return last_status;
}

void print_motd() {
    int fd = open("/etc/motd", O_RDONLY);
    if (fd < 0) return;
    char buf[512];
    int n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) write(1, buf, n);
    close(fd);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && !strcmp(argv[1], "-c")) {
        char line[512];
        strlcpy(line, argv[2], sizeof(line));
        run_line(line);
        return last_status;
    }
    if (argc >= 2) return run_script(argv[1]);

    print_motd();
    char line[512], cwd[256];
    for (;;) {
        reap_background();
        getcwd(cwd, sizeof(cwd));
        printf(ANSI_BOLD ANSI_GREEN "x86os" ANSI_RESET ":" ANSI_BOLD ANSI_BLUE "%s" ANSI_RESET "$ ", cwd);
        int n = read_line(0, line, sizeof(line));
        if (n < 0) {
            printf("exit\n");
            break;
        }
        run_line(line);
    }
    return 0;
}
