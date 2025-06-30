# demo.sh - a quick tour (run with: sh /home/demo.sh)
echo "== threads + semaphores: producer/consumer =="
prodcons 3 2 1000
echo
echo "== mutexes: dining philosophers =="
philosophers 5 3
echo
echo "== race condition vs. mutex =="
race 4 30000
echo
echo "== preemption: two CPU-bound processes share the CPU =="
spin A 1 &
spin B 1
wait
echo
echo "== demand paging =="
memtest 16
echo
echo "== fault isolation: this process crashes, the kernel doesn't =="
segv null
echo "segv exited with status $?"
echo
echo "== pipes and redirection =="
ls /bin | wc
echo "written by demo.sh" > /home/demo.out
cat /home/demo.out
rm /home/demo.out
echo
ps
