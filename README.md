<!-- SPDX-License-Identifier: BSD-2-Clause
Copyright (c) 2026 The Blueberry Pie OS Authors -->

# pielogin

pielogin installs the login manager `/usr/libexec/pie-login`. Launchd runs `com.blueberrypieos.login` as root. The job waits for the
display service. Its log is `/var/log/pie-login.log`.

## Login rules

A login user has UID 501 or higher, a shell from `getusershell()` and
a home directory. The account must pass the account checks in
`/etc/pam.d/pie-login`. Run `/usr/libexec/pie-login --list-users` to
list eligible names. Each package configuration adds eligible users to
the video group. Add later users when creating their accounts.

With `dpkg --root` and `--force-script-chrootless`, the package installs its
files only. The image adds its users to the video group itself, and launchd
loads the job at boot. Build a new image to replace version 1 in an image.
Its scripts act on the build machine.

The job waits for an eligible account. By default Weston runs the greeter
as `_greeter` in the kiosk shell, even for a single eligible user.
To enable automatic login, put one line in `/etc/pie/login.conf`.

```
autologin=NAME
```

Replace `NAME` with the exact login name of an eligible user. Use a regular
file owned by root with mode `0644` or `0600`. The manager logs and ignores
unsafe files, including symbolic links and files writable by group or others.
It reads the setting at the start of each login cycle. The image provides
this file for its initial user. Package upgrades leave the setting alone.
Remove the line to require a password at the next login.

To set the language of the desktop, put one line in `/etc/pie/locale.conf`.

```
LANG=NAME
```

`NAME` is a directory in `/usr/share/locale`, or `C` or `POSIX`. The file
follows the same rules as `login.conf`. The manager only reads it. It gives
`LANG` to each session it starts, the greeter included. It uses `C.UTF-8`
if the file is missing, unsafe or invalid, or if the locale is missing.
A change takes effect at the next login.

The greeter's Weston reads `/etc/pie/greeter-weston.ini`. Set the keyboard
layout of the login screen there with `keymap_layout`. Package upgrades keep
your changes. The manager uses `/usr/share/pie-login/greeter-weston.ini`
if that file is missing or unsafe, or if not everyone may read it. Keep the
`autolaunch` section. It starts the greeter.

The manager checks the list every five seconds and after an invalid choice.
It restarts login when the list changes.
Choose a name with the direction pad and A, arrows and Enter, a click or a tap.
Enter the password at the prompt. Use the keyboard
or select keys on screen. B erases a character and returns to the picker
when the field is empty. OK or Enter submits. Cancel or Escape goes back.
The greeter clears the field after each attempt and displays the PAM error.

## Session lifetime

The manager clears the PAM password after authentication. It establishes
credentials before opening the PAM session and deletes them after closing it.
Each Weston leader gets a fresh audit session, a new POSIX session with
the account's login name and a private directory at `/var/run/user/UID`.
The manager sets the soft core limit to zero and preserves the hard limit.
The manager creates `/private/var/run/pie-login-seat-AUDIT` as root with
mode `0711`. AUDIT is the audit session ID. The path uses `/private/var`
because `/var` is a symbolic link. Each parent must be a root-owned
directory with search permission for everyone. The manager rejects
symbolic links, group or other write permission and existing session
directories.

The manager starts seatd for the leader PID and authorizes the display.
It uses `-u NAME` for a socket with mode `0700`.
It passes `/private/var/run/pie-login-seat-AUDIT/seatd.sock` to seatd with `-s`
and to Weston in `SEATD_SOCK`.
The leader changes to the account and starts `/usr/bin/pie-weston`.
Weston and its clients run as that account.
Weston and seatd use `/dev/null` for standard input, output and error.
The manager keeps its log.

When Weston exits, the manager requests display deauthorization.
It sends TERM to the audit session. After five seconds it scans for
members and sends STOP and KILL for up to five more seconds.
It stops seatd and removes its socket directory. A child running as the
account empties the runtime directory at startup and logout. It checks
the device, inode and owner of each directory. The manager closes the PAM session.
If the display request failed, the manager keeps the leader PID and
retries until the service responds or the manager shuts down.

Before releasing the leader, the manager checks its audit session ID,
records it in `/var/run/user/.pie-login` and subscribes to
`/dev/auditsessions`. It watches for `AUE_SESSION_END` for that ID.
The kernel sends this event when the last process leaves. A port
reference can keep the session object alive after that point.

The manager also writes the user ID as text to `/var/run/user/.session-user`,
owned by root with mode `0644`. The sound service reads it. The file exists
from the start of a user's session until the manager begins to end it. The
greeter writes none. The manager removes a file left over from an earlier
run when it starts and before each session, and tries again if that fails.

If the event stream fails or display cleanup holds the leader PID,
the manager checks the processes directly. It skips the exited leader
while reserving its PID. On restart the manager clears display access
before checking the record. It discards an incomplete record.

### Recovering a blocked login

A surviving process blocks the next login. The manager stays running and
repeats TERM for five seconds, then STOP and KILL every second. It removes
the record once the session is empty. Repeated warnings appear at most
once a minute per check.

From an administrative shell, read `/var/log/pie-login.log` for the audit
session ID and PID. Inspect the process with `ps -p PID -o user,pid,state,command`.
If it is waiting for I/O, restore the affected service or storage. For a
display retry, check that the display service is running. Keep the record
in place while the manager retries. If the process stays stuck, reboot
the system. A restart of the manager alone resumes cleanup.

### Subsequent sessions

Login starts again. Five consecutive sessions shorter than ten seconds
trigger a thirty-second pause.

An upgrade that replaces the manager keeps the active user session running.
The manager runs the installed binary after logout or at the greeter's
next account check. A changed launchd job reloads during configuration.
