# Bionic (Android) pieces of the fingerprint stack, without the NDK: clang + lld.
# Link-time stubs only; at run time the tablet's own bionic is used.
CC = clang --target=aarch64-linux-android30 -fuse-ld=lld
CFLAGS = -O2 -Wall -nostdlibinc -ffreestanding -fno-stack-protector
O = out

all: $(O)/libQSEEComAPI.so $(O)/fp-hal $(O)/libgts7xlprop.so $(O)/libqseelog.so

$(O)/stub/libc.so $(O)/stub/liblog.so $(O)/stub/libdl.so:
	mkdir -p $(O)/stub
	for f in socket connect read write close calloc malloc free strlen strcmp printf fprintf fflush \
		usleep sleep pthread_create __libc_init __stack_chk_fail memset memcpy fgets atoi strtoul \
		snprintf getpid mkdir dprintf open; do echo "void $$f(void) {}"; done > $(O)/stub/libc.c
	echo "void *stdout; void *stderr; void *stdin;" >> $(O)/stub/libc.c
	$(CC) -shared -nostdlib -fPIC -fno-builtin -w -Wl,-soname,libc.so -o $(O)/stub/libc.so $(O)/stub/libc.c
	echo "void __android_log_print(void) {}" > $(O)/stub/liblog.c
	$(CC) -shared -nostdlib -fPIC -Wl,-soname,liblog.so -o $(O)/stub/liblog.so $(O)/stub/liblog.c
	printf 'void dlopen(void) {}\nvoid dlsym(void) {}\nvoid dlerror(void) {}\n' > $(O)/stub/libdl.c
	$(CC) -shared -nostdlib -fPIC -Wl,-soname,libdl.so -o $(O)/stub/libdl.so $(O)/stub/libdl.c

$(O)/libQSEEComAPI.so: qseecom-shim.c $(O)/stub/libc.so $(O)/stub/liblog.so
	$(CC) $(CFLAGS) -fPIC -shared -nostdlib -Wl,-soname,libQSEEComAPI.so \
		-o $@ qseecom-shim.c -L$(O)/stub -lc -llog

$(O)/libgts7xlprop.so: prop-shim.c $(O)/stub/libc.so
	$(CC) $(CFLAGS) -fPIC -shared -nostdlib -Wl,-soname,libgts7xlprop.so \
		-o $@ prop-shim.c -L$(O)/stub -lc

$(O)/libqseelog.so: qsee-log.c $(O)/stub/libc.so $(O)/stub/libdl.so
	$(CC) $(CFLAGS) -fPIC -shared -nostdlib -Wl,-soname,libqseelog.so \
		-o $@ qsee-log.c -L$(O)/stub -lc -ldl

$(O)/fp-hal: ../gnss/start.S fp-hal.c $(O)/stub/libc.so $(O)/stub/libdl.so
	$(CC) $(CFLAGS) -fPIE -pie -nostdlib -Wl,--dynamic-linker=/system/bin/linker64 \
		-o $@ ../gnss/start.S fp-hal.c -L$(O)/stub -lc -ldl

clean:
	rm -rf $(O)
