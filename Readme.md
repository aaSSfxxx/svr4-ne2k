# NE2000 driver for UNIX System V Release 4.0

## Summary

This is an attempt to develop a driver for the NE2000-like ISA cards, which
are not supported "out-of-the-box" by old SVR4. I started this project in
order to get in touch with driver development, and because it's fun to try
to make old dinosaur UNIXes great again !

The driver implements the minimal DLPI interface making it to work with
the SVR4's TCP/IP stack. It doesn't support advanced features (multicast, promisc mode, ...)
This driver is developed on SVR Release 4.0 Version 3.0 and USL UNIX SVR 4.2.

## Usage
C Development Environment must be installed on the target system to build
the driver. The Makefile provided has a "make srcfloppy" to create a CPIO
archive of the source tree, to ease transfer to the target system (it creates a
1.44M floppy). Decompress the archive through `cpio -ivd < /dev/dsk/f03ht`.

Then edit "drv/ID/System", to change the IRQ and I/O base ports of the card
(starting the 6th column). By default, it's IRQ 5, and 0x300-0x31f in the source tree.

Then, type `cd drv; make install`. It will build and install the driver on the system.

### Network configuration for SVR 4.0
- In the /etc/inet/strcf file, add the line `cenet ip /dev/ne emd 0` before `loopback ip`.
- Add the machine's hostname and the desired IP address into /etc/hosts
- Uncomment (if not already done) the lines:
```
echo "/usr/sbin/ifconfig emd${EMDMAJOR} `uname -n` up -trailers" >>$LOG
      /usr/sbin/ifconfig emd${EMDMAJOR} `uname -n` up -trailers  >>$LOG 2>>$LOG
```
- Restart the machine

### Network configuration for SVR 4.2 (UnixWare 1.x, Consensys...)
- Add the machine's hostname and the desired IP address into /etc/hosts
- Add a line like this:
```
ne:0:<IP or hostname>:/dev/ne0:netmask 0xffffff00 broadcast <bcast address> -trailers::
```
- Restart the machine

## TODO
- Polish DLPI implementation
- Testing
- Make proper SVR4 packages for easy installation
- In future, far, far away, handle the PCI-variant NE2000

## License

This code is licensed under the WTFPL.