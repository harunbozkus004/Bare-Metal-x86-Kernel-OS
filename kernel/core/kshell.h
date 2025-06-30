#pragma once

// Fallback shell that runs inside the kernel when no disk / no /bin/sh is
// available.  Offers diagnostics (ps, mem, tests) and power control.
void kshell_run();
