# Smart OS - Part 4: I/O Management

Linux kernel module (C) that provides /dev/smartos_io with a ring buffer,
blocking and non-blocking I/O, poll, ioctl commands, a simulated interrupt
generator and /proc/smartos_io statistics.

## Build and run (Ubuntu)

    sudo apt install -y build-essential linux-headers-$(uname -r)
    make
    sudo insmod smartos_io.ko
    sudo ./io_selftest
    cat /proc/smartos_io
    sudo rmmod smartos_io

Tested on Ubuntu, kernel 7.0.0-44-generic.
