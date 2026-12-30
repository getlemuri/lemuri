# Changelog

What changes for users, version by version. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow [Semantic Versioning](https://semver.org/).

## [Unreleased]

### Added
- A notification when servers have security updates to install or need a restart: one a day at most, for all of them
  together, and nothing is told twice. A server that installs its updates by itself is told only if they are still
  there after two days. It can be turned off in Settings, Servers.
- Notifications have Lemuri's name and icon and a button that opens the server. A new one takes the place of the one
  before about the same thing, such as a server that is back.

### Fixed
- On Debian 12, a program that scrolls a part of the screen only (vim, less, tmux), in a terminal then made smaller,
  could make libvterm write outside its memory and close Lemuri. The part is let go at a smaller size, as it already
  was with newer versions of libvterm.

## [0.2.3] - 2026-12-29

### Added
- The list of servers says what they need today: how many have security updates, are to be rebooted, have a disk over
  80% or cannot be reached. A click leaves only those, and opens them side by side. A new column shows each server's
  updates and reboot, with when they were read; a click on a column's head sorts by it. Updates are read at most once an
  hour, only from servers Lemuri has just signed in to, or with Check now.
- Input methods write in the terminal: Chinese, Japanese and Korean, and what a dead key, Compose or an emoji picker
  makes through them. What is being composed shows at the cursor.
- Settings › Appearance says how much memory the scrollback may take for each terminal.
- A notification when a server that answered stops (after two checks in a row, the second a minute later), when it is
  back, and when a disk goes over 90%, once until it has room again. All the servers at once are one notification:
  this computer's network. Settings › Servers turns them off.
- Saved commands: from the button over a terminal, its right click menu or Ctrl+Shift+K, a command is written at the
  prompt; Enter stays yours. What changes each time is written as {{service}} and asked. In a tab that types in all its
  parts, Lemuri first shows the command and the terminals it goes to.
- Servers can be marked as in production, one by one or a folder at a time: their terminals have a red band and border,
  and pasting more than one line, or typing in all the parts of a tab at once, asks first.

### Changed
- The pointer becomes a hand over the lines of a menu that can be clicked.
- A terminal scrolled back stays where it is while new output arrives (tail -f, a build, docker logs -f), with a button
  "New output" that goes to the bottom, as typing does. The search stays on its match too.
- The + beside the tabs always opens a local shell; it used to open another session of the server in view.
  A second terminal of the same server is now in the menu of the host, Open another console.

### Fixed
- A title or a link from a server, or in a file shown with cat, with a control character after the ESC meant to end it
  made Lemuri read far outside its memory and close. Found by the new fuzz test of the terminal.
- A program that puts back a cursor saved before the terminal was made smaller, asking for it in an unusual way, made
  libvterm write outside its memory and could close Lemuri. Found by the same test.
- A sequence from a server cut in half by a change of the window's size could make libvterm write outside its memory and
  close Lemuri. Found by the same test.
- Sequences written in the middle of an unfinished title, link or terminal query were not checked, and could make
  libvterm write outside its memory and close Lemuri; on Debian 12, whose libvterm is older, also in simpler ways. The
  check was compared with libvterm's own reader, over every short sequence.
- A host shared by a contact with a date too large for a number is refused; what it gave was undefined.
- Why a connection failed is shown whole: on more than one line, its first and last were cut.
- With the scrollback full, the selection and the matches of a search no longer slide off their text as lines go.
- With two tabs of the same host, or two local shells, a click on the other tab lit it but left the terminal
  of the previous one in view. It now shows its own.
- A terminal made narrower and then wider again gets its long lines back: they are broken again at the new width, on
  the screen and in the scrollback, instead of staying cut. Also when the size changes under vim, less or htop.
- A program or a server could freeze Lemuri, or close it, with the sequence that repeats a character (CSI b).
- A sequence with more than 16 parameters, from a server or in a file shown with cat, made libvterm write outside its
  memory and closed Lemuri. The parameters too many are now dropped.

## [0.2.2] - 2026-12-09

### Added
- The mouse reaches the programs that ask for it: clicks, drags and the wheel in htop, mc, ranger, vim with
  `mouse=a`, neovim, tmux and byobu with `mouse on`. Shift keeps the mouse for Lemuri, to select and paste, and
  Shift+right click opens the terminal's menu.
- The wheel moves through less, man, journalctl and vim (the alternate screen) instead of doing nothing.
- Search in a terminal: the lens over it, Ctrl+Shift+F (Cmd+F on a Mac) or Find… in the right click menu opens a bar at its top that
  finds in the whole scrollback, with every match lit and how many there are; Enter goes to the one above,
  Shift+Enter to the one below, Esc closes it. Match case and regular expressions on request; a selection on one line
  is looked for at once.
- A third click selects the whole line.
- Links open with a click, as in a browser: web addresses written in the text, and the links programs mark with
  OSC 8 (systemd, gcc, `ls --hyperlink`, delta...). Under the mouse a link is underlined, with a hand and its address
  in a tip, since a marked link may say something else than where it goes. A drag from a link still selects; over a
  program that takes the mouse (htop, tmux) the click is the program's and Ctrl+click (Cmd+click on a Mac) opens.
  Only web addresses open (http, https, ftp): never a file of the server.
- The cursor takes the shape a program asks for: a bar in vim's insert mode, an underline, a block again.
- Tunnels for each host: local (ssh -L, a port of this computer to an address the server reaches, such as its web
  page), remote (ssh -R) and SOCKS (ssh -D), made in the host's menu › Tunnels… and saved with it. Those marked Auto
  start when a terminal of the host connects; the others from the tunnel button over the terminal, which turns green
  with how many run (red if one failed) and opens a running local one in the browser. They stop with their terminal,
  and a second terminal of the same host does not start them twice.
- A server connection lost after it worked (the network, a VPN, the server restarted) no longer covers the terminal:
  what it showed stays, a band at its foot says the connection is lost, and Enter (or a click on the band) connects
  again in the same terminal and in the same place of the split. What the program that was running had left on (the
  alternate screen, the mouse) is turned off first.
- The bell of a terminal out of sight (another tab, the window behind others) puts an amber dot on its tab until it
  is looked at, and the window asks for attention in the task bar. A bell in the terminal being used does nothing.
- Notifications that programs ask for (OSC 9, OSC 777, as in `printf '\e]9;Backup done\a'`) are shown by the system
  when their terminal is out of sight, one every five seconds per terminal at most.
- Terminal menu › Open here: the local shell, this host or any other in place of the terminal clicked, in the same
  place of the split (that terminal is closed). A number beside each, changed with − and +, opens up to four of it
  at once, as a grid two to a row from left to right.
- Settings › Appearance: how many lines each terminal keeps above its screen, from 1,000 to 100,000 (10,000 unless
  changed), applied at once to the open terminals.

### Changed
- Servers opened together (a launch group, a folder's "Open all, split") fill each tab of four from left to right,
  two to a row: with three, the third goes across the bottom instead of under the second on the right.
- Terminals have slightly rounded corners.
- A terminal keeps 10,000 lines instead of 5,000, each without the blank cells at its end: a long scrollback takes a
  fraction of the memory it took.

### Fixed
- A terminal whose host has a tunnel running answers within a few milliseconds again: its shell looked at the
  connection every 20 ms while others used it (now 5). Measured with `core_test.py --only "...,tunnel load"`: 0.4 ms
  with no SOCKS connection, 5 ms with 64 idle ones, about 36 ms with 64 busy ones.
- Keys typed over SSH go out at once (TCP_NODELAY, as OpenSSH sets it for an interactive session).
- Closing a local shell hangs up the program in front of it too (a server started from it), as closing a terminal
  window does; one that ignores the hang-up no longer keeps Lemuri's backend from quitting.
- A local shell could stay on "connecting", without its prompt: it started before the backend's reply had given its
  id to the app, and what it said first was dropped. It now starts once the reply has gone.
- Two remote tunnels (-R) of one terminal: a connection to one port could be carried to the other tunnel's
  destination, since libssh hands over the next forwarded connection whatever its port. Each now reaches its own.
- A tunnel carries at most 64 connections at once (a browser on the SOCKS port opens many): past them a new one is
  refused, and the shell on the same connection stays quick.
- A SOCKS tunnel listens on this computer only. The tunnels window says which tunnels others could reach: a local one
  on another address (anyone on the network), and a remote one on another address (anyone who reaches the server,
  often the whole Internet). The rules are the backend's only (`tunnel.check`), the window asks them.
- Struck-out text (git, neovim, Markdown) is drawn struck out instead of plain.

## [0.2.1] - 2026-12-02

### Added
- A server that stops answering (the network or a VPN gone) is said at the foot of its terminal, with how long it
  has been so, instead of a terminal that just freezes; "Connected again" when it answers.
- Settings › Terminal: the font and its size, the background and text colours, and whether the line being typed on is
  lit. Ctrl+plus, Ctrl+minus and Ctrl+0 zoom one terminal.
- A menu bar instead of the side bar of icons, chosen in Settings › Appearance.
- `lemuri --ssh NAME` opens the shell of a server in the list right in the terminal it is typed in (Terminator, GNOME
  Terminal...), without the window. It signs in as the window does: the key, the jump hosts, the password saved in the
  vault, `~/.ssh/known_hosts`. Questions such as a new host key or the master password are asked in the terminal.
  `lemuri --ssh` with no name lists the servers, and part of a name is enough when only one server matches it.

### Changed
- The files of this computer and of the server no longer take the terminal's place: the folder button lowers them
  over the top of the terminal like a drawer, and the terminal goes on below them, its prompt in sight. Dragging the
  drawer's bottom edge gives the files more or less room; the same button raises them again.
- The terminal colour buttons in the settings show the theme's own colour when it is left to the theme.
- Faster file transfers: downloads keep up to 4 MB asked for at once instead of waiting for each 32 KB, about ten
  times faster on a distant server (from 0.7 to 8–10 MB/s at 40 ms), as fast as OpenSSH's sftp. Uploads too where
  the system's libssh is 0.11 or later; with libssh 0.10 (Ubuntu 24.04) they go as before.

### Fixed
- `exit` in the first terminal of a split tab, then in the local shell that took its place, leaves the tab's other
  terminals in view instead of jumping to another tab (the first local one).
- Deleting a folder in the file view stops if the server lists a name with a "/" in it, instead of deleting the path
  that name points to. Only a hostile or broken server sends one.

## [0.1.5] - 2026-11-30

Note: on 2026-11-30 this same version was published by mistake as 0.2.0, and withdrawn half an hour later. The two
are identical. Whoever installed 0.2.0 gets the next updates as usual: the next version is numbered above it
(0.2.1 or later).

### Added
- Themes, in Settings › Appearance: Lemuri (the dark one so far), Night blue, Graphite and Light. The terminal takes
  the theme's colours too (on Light, a white terminal with darker ANSI colours), and so does ghost mode's see-through
  veil. The theme changes at once, without a restart: open terminals keep their sessions and their text.

### Changed
- The app icon: its tile is near black now, with a hint of green behind the lemur.
- The band over each terminal shades across like the window behind the tabs, and thin lines set the host apart from
  the title and the title from the commands. The terminal being typed in has a thin green line along its top,
  brightest in the middle, on the first terminal already at launch and on each pane of a split tab. The head over the
  hosts on the left is as tall as the tabs and the band, so their lines meet.
- The status bar is shorter: the number of sessions by the terminal icon, then the team and the vault as icons alone,
  green when ready or open and red when not, with the words in their tooltips.
- The update window shows each step with its mark (done, in progress, failed) and what it gave (the size, the key
  that signed, the versions), and below, as in Synaptic, the output of apt as it comes. Long texts wrap instead of
  being cut, and a failure says apt's own reason.

### Removed
- The bottom panel (Terminal, Task, Sessions) and its button in the activity bar, and the local shell of ghost mode,
  which came from that panel.

### Fixed
- The .deb from GitHub installs on Ubuntu 25.04 and later and on Debian 13, where some Qt libraries are named without
  the t64 suffix: apt refused it there, and the update from an earlier version failed.

## [0.1.4] - 2026-11-27

### Added
- Packages for Debian 12 and 13 (amd64 and arm64), built by the openSUSE Build Service and updated by apt; the PPA for
  Ubuntu 24.04, 26.04 and 26.10.

### Fixed
- Lemuri builds with libvterm 0.1, the one in Debian 12.

## [0.1.3] - 2026-11-27

### Added
- Over every server terminal, next to the gauge, a folder: the terminal gives way to the files of this computer (left)
  and of the server (right), in the folder the shell is in. A double click or a drag copies files across; new folder,
  rename and delete on both sides (here, to the trash). The same button, now a terminal, brings the terminal back.
- Ghost mode has the files view too, see-through like the terminal, and the Team page: a *Team* button in its left
  column (or *Team* in the status bar) shows it under the tabs; the button again, the *Terminal* one now beside it, or a
  tab brings the terminal back.
- *Recent servers*, a clock under the ghost in the left column (or **Ctrl+Shift+O**, over the terminals and in ghost
  mode too): the last 5 servers started, numbered; a
  number (or a click) opens it, or shows its terminal if it is already open. The list survives a restart.

- Several servers at once, split in a tab: four to a tab as a grid (two side by side; three with one on the left and
  two on the right; four two by two), more in more tabs. *Open all, split* on a folder opens its servers; *launch
  groups*, in the menu of the clock button (or Ctrl+Shift+O), are named lists of servers in their order, from any
  folder, made and changed there.

### Changed
- The app icon and the splash screen take the app's dark slate green in place of the blue.
- Every terminal has a band across its top, fading into it, as Terminator's title bars: the host on the left, what
  the shell says it is doing (user@host: folder) in the middle, the gauge and the commands on the right; the shell
  starts right under it instead of under the commands.
- The scroll bar of the terminals is a thin faint line, shown only with lines to scroll back to; wider under the mouse.
- The menus have slightly rounded corners and the backdrop's dark green shade.
- The host tree starts closed (the *Hosts* button opens it): the normal window reopens it only if it was open last
  time; the ghost window always starts without it.
- With the vault locked, the Team page shows only a sign-in with the master password (choosing one, when there is no
  vault yet); the contacts, the hosts received and the local network appear once it is open.
- The Team page is simpler: the key in one line with *Send my key* and *Paste a host*, the incoming hosts only when
  there are some, contacts and local network side by side on a wide window, shorter texts (the details in the tooltips).

## [0.1.2] - 2026-11-27

### Fixed
- The first start after an update showed the new texts as `!key!` (the dock question), until the next start.
- A terminal scrolled back could crash Lemuri when it grew taller.
- Ghost mode stayed stuck when the window was maximized on a screen without panels.

## [0.1.1] - 2026-11-26

### Added
- Lemuri in the GNOME dock: asked once at the first start, and a choice in *Settings → Appearance*.
- `debian/`: a package for a PPA or a distribution, in `/usr` and updated by apt (`-DLEMURI_SELF_UPDATE=OFF`), with
  AppStream data for the software centres.
- Downloading a folder that is already here asks once, saying how many files would be replaced; very large downloads
  are asked about, and refused if the disk has no room.
- An eye in every password field shows what is typed.
- The drop-down lists have their arrow.
- At the top right of every terminal, a green terminal icon and the name of its server (of the shell, for this computer).
- The main window and the dialogs have a dark shaded backdrop, from near black at the top left to a dark slate green at the bottom right, crossed by soft waves; panels let it show through, the terminals stay black.

### Changed
- The commands over a terminal reach its right edge, over the scroll bar, which starts just under them.
- In ghost mode the host tree has the same scroll bar as the rest of the app.
- Over each terminal, an X closes that pane (the whole tab when it is the only one) where the bin removing the server used to be; the server is still removed from the tree.
- The reachability check is every 5 or 15 minutes (every minute is gone), skips hosts with a connection already open,
  and tries at most 16 hosts at a time.
- The background readings never use keys that want a touch (FIDO, `sk-`), nor an ssh-agent holding one.
- `SECURITY.md` says what Lemuri does on your servers in the background, and what the backup key does not protect
  against.
- The button that deletes, in a dialog, is filled red with white text; red text elsewhere is lighter and easier
  to read.

### Fixed
- In *Settings*, ticking the Tailscale/100.64 option did not enable Apply.
- The text of a dialog could get less height than it needs, cut at the top and the bottom (*Delete folder*).

## [0.1.0] - 2026-11-22

The first release.

### Added
- Servers in folders, with their state, disk usage, pending updates (and how many are security fixes), whether a reboot is needed, and an SSH security check of each one.
- Shells in tabs and split panes, synced typing across the parts of a tab, a local shell, jump hosts like `ssh -J` with every host key checked against `known_hosts`.
- Files over SFTP from the terminal: drop files on it to upload them, right-click a name listed by `ls` to download it; progress and cancel in the status bar.
- An encrypted vault for passwords (AES-GCM, key from the master password with Argon2id).
- Sharing hosts with your contacts, sealed for them and signed by you, as encrypted text or directly over the local network; PCs are linked with a 6-digit code compared on both screens, and only while the receiving PC waits for a link (*Team → Wait for a link*).
- Encrypted backups of hosts, vault and the SSH keys you tick; a `~/.ssh/config` in a backup is never imported unless ticked, and whatever in it is more than a plain setting is named first.
- Import of `~/.ssh/config`.
- Ghost mode: a see-through terminal that docks to an edge of the screen; `lemuri --toggle` shows or hides the running copy (for a global shortcut).
- Settings, an activity log, a splash screen, English and Italian.
- Linux package (.deb), about 1.3 MB, that updates itself from the releases of this repository: only a package signed by a release key and newer than the installed one is installed, checked again as root.
- Reads the data of the first Lemuri (`~/.lemuri` and its settings), and exchanges hosts with it.
