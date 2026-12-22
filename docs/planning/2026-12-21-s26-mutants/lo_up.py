#!/usr/bin/env python3
"""Brings the loopback interface up in a fresh network namespace (no `ip` on the cloud box): the first step of `unshare -n sh -c 'python3 lo_up.py && ...'`.

The review pass of S26 round 3 runs test_netsock in a namespace with the loopback DOWN (a socket that binds and cannot send: it must end Skipped, exit 77) and in one with the loopback up and
net.ipv4.ip_nonlocal_bind=1 (the bind of an address that is not the machine's succeeds: that sub-case must end Skipped by its own line). Linux only, as root.
"""
import fcntl
import socket
import struct

SIOCGIFFLAGS, SIOCSIFFLAGS, IFF_UP = 0x8913, 0x8914, 0x1
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
flags = struct.unpack("16sH14s", fcntl.ioctl(s, SIOCGIFFLAGS, struct.pack("16sH14s", b"lo", 0, b"")))[1]
fcntl.ioctl(s, SIOCSIFFLAGS, struct.pack("16sH14s", b"lo", flags | IFF_UP, b""))
