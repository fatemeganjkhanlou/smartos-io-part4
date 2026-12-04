obj-m += smartos_io.o

all:
	make -C /lib/modules/$(shell uname -r)/build M=$(PWD) modules
	gcc -Wall -o ioctl_test ioctl_test.c
	gcc -Wall -o io_selftest io_selftest.c

clean:
	make -C /lib/modules/$(shell uname -r)/build M=$(PWD) clean
	rm -f ioctl_test io_selftest
