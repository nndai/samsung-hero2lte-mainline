CC = aarch64-linux-gnu-gcc
SYSROOT ?= $(HOME)/.cache/ss7e-noble
USR = $(SYSROOT)/root/usr
LIB = $(USR)/lib/aarch64-linux-gnu
CPPFLAGS = -I$(USR)/include/aarch64-linux-gnu -I$(USR)/include -I$(USR)/include/libnl3 -D_GNU_SOURCE -D_FORTIFY_SOURCE=2
CFLAGS = -std=gnu17 -O2 -fstack-protector-strong -Wall -Wextra -Wformat=2 -Wno-unused-parameter
LDFLAGS = -Wl,-z,relro,-z,now,--allow-shlib-undefined -s -L$(LIB)
all: monitor docker-list wifi-control
wifi-control: wifi-control.o
	$(CC) $(LDFLAGS) -o $@ $^ -lcrypto -ljson-c
monitor: main.o metrics.o network.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LIB)/libevent_openssl.a $(LIB)/libevent.a -lssl -lcrypto -lsystemd -ljson-c -lnl-genl-3 -lnl-3 -lm
docker-list: docker.o
	$(CC) $(LDFLAGS) -o $@ $^ -lcurl -ljson-c
main.o metrics.o network.o: metrics.h
clean:
	rm -f monitor docker-list wifi-control *.o
