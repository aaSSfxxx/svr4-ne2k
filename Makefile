all: 
	cd src; make
	cd test; make
	cp ID/* out/
	cp src/Driver.o out
	cp src/Space.c out

install: all
	cp src/sys/ne2k.h /usr/include/sys/
	/etc/conf/bin/idinstall -d ne2k
	cd out; /etc/conf/bin/idinstall -a ne2k
	/etc/conf/bin/idbuild

clean:
	cd src; make clean
	cd test; make clean

srcfloppy: clean
	rm -f out/*
	find * -print | cpio -o > /tmp/sources.cpio
	truncate -s 1474560 out/sources.img
	dd if=/tmp/sources.cpio of=out/sources.img conv=notrunc
	rm /tmp/sources.cpio