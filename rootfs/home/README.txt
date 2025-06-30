This file lives on an ext2 file system built by tools/mkext2.py and read by
the kernel's own ext2 driver over an ATA (IDE) disk in PIO mode.

Things to try from the shell:
  mkdir notes; echo "hello ext2" > notes/a.txt; cat notes/a.txt
  ls -l /test               (files using direct, indirect and double-indirect blocks)
  hexdump /test/large.bin 64
  cat /etc/motd | grep Try | wc
  stat /test/large.bin
Everything you write persists in build/disk.img across reboots.
