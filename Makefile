# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The Blueberry Pie OS Authors
# Usage: make CC=compiler SYSROOT=directory CFLAGS=flags LDFLAGS=flags O=directory
O ?= build
SCANNER ?= wayland-scanner
WARN = -std=c11 -D_DARWIN_C_SOURCE -Wall -Wextra -Wno-unused-parameter
LOGIN = main.c users.c auth.c wire.c runtime.c session.c audit.c display.c
GREETER = wayland.c greeter.c draw.c wire.c
LOGIN_OBJS = $(LOGIN:%.c=$(O)/login/%.o)
GREETER_OBJS = $(GREETER:%.c=$(O)/greeter/%.o) $(O)/greeter/xdg-shell.o $(O)/greeter/pie-gamepad.o
XDG = $(SYSROOT)/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
PAD = $(SYSROOT)/usr/share/pie-wayland-protocols/pie/pie-gamepad-v1.xml

all: $(O)/pie-login $(O)/pie-greeter

$(O) $(O)/login $(O)/greeter:
	mkdir -p $@

$(O)/login/%.o: %.c login.h wire.h | $(O)/login
	$(CC) $(CFLAGS) $(WARN) -c $< -o $@

$(O)/pie-login: $(LOGIN_OBJS) | $(O)
	$(CC) $(CFLAGS) $(LOGIN_OBJS) $(LDFLAGS) -lpam -lbsm -o $@

$(O)/xdg-shell.c $(O)/xdg-shell.h: $(XDG) | $(O)
	$(SCANNER) $(if $(filter %.h,$@),client-header,private-code) $< $@

$(O)/pie-gamepad.c $(O)/pie-gamepad.h: $(PAD) | $(O)
	$(SCANNER) $(if $(filter %.h,$@),client-header,private-code) $< $@

$(O)/greeter/%.o: %.c greeter.h wire.h $(O)/xdg-shell.h $(O)/pie-gamepad.h | $(O)/greeter
	$(CC) $(CFLAGS) $(WARN) -I$(O) -c $< -o $@

$(O)/greeter/%.o: $(O)/%.c | $(O)/greeter
	$(CC) $(CFLAGS) $(WARN) -I$(O) -c $< -o $@

$(O)/pie-greeter: $(GREETER_OBJS) | $(O)
	$(CC) $(CFLAGS) $(GREETER_OBJS) $(LDFLAGS) -lcairo -lwayland-client -lxkbcommon -o $@

install: all
	install -Dm755 $(O)/pie-login $(DESTDIR)/usr/libexec/pie-login
	install -Dm755 $(O)/pie-greeter $(DESTDIR)/usr/libexec/pie-greeter
	install -Dm644 launchd/com.blueberrypieos.login.plist $(DESTDIR)/System/Library/LaunchDaemons/com.blueberrypieos.login.plist
	install -Dm644 greeter-weston.ini $(DESTDIR)/usr/share/pie-login/greeter-weston.ini
	install -Dm644 greeter-weston.ini $(DESTDIR)/etc/pie/greeter-weston.ini
	install -Dm644 pam/pie-login $(DESTDIR)/etc/pam.d/pie-login

.PHONY: all install
