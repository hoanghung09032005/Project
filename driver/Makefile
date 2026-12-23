obj-m := sbpipe.o
KDIR := /lib/modules/$(shell uname -r)/build
all:
	$(MAKE) -C $(KDIR) M=$(PWD) CC=x86_64-linux-gnu-gcc modules
buggy:
	$(MAKE) -C $(KDIR) M=$(PWD) CC=x86_64-linux-gnu-gcc ccflags-y=-DSBPIPE_BUGGY_NOLOCK modules
clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
