# Coffer

A Bitwarden client for [Omarchy](https://omarchy.org), driven from the keyboard with nvim's keys. It shows folders and item types, finds, copies and edits, fits any window width, and follows the Omarchy theme.

Coffer leaves the encryption of your vault, and all contact with Bitwarden, to Bitwarden's own command-line tool, `bw`. It runs `bw` in the background and talks to it over a private connection that no other program can use. No network port is opened. The one thing Coffer encrypts itself is an unsaved form, to keep it through a lock, and that only in memory.

It works with bitwarden.com, bitwarden.eu and servers of your own.

Coffer is an unofficial client. It is not made, endorsed or supported by Bitwarden, and "Bitwarden" is a trademark of Bitwarden Inc. It is young, and nobody has audited it independently, so keep an export of your vault before you turn editing on.

## Install

Coffer needs these Arch packages:

```
sudo pacman -S --needed base-devel cmake openssl python qt6-base qt6-declarative qt6-svg wayland wayland-protocols
```

And the official `bw`:

```
bin/get-bw
```

This puts Bitwarden's open-source build from their release page into `~/.local/bin`, after checking its checksum. It takes the newest release that is at least a week old. Run it again to update. `~/.local/bin` must be in the `PATH` of your desktop session. Arch's `bitwarden-cli` package should do as well, but it needs one certain Node package, which may conflict with the Node you have. It is also a little less private: other programs you run may be able to open a debugger in a `bw` that runs on the system's Node. The one from `bin/get-bw` just ends when they try.

Then build and install Coffer for your user:

```
bin/build
cmake --install build --prefix ~/.local
```

It is now in the launcher. To update, do the same again, and quit Coffer if it is running: until then a new start only shows the old one.

To remove it, choose "Log out" on the lock screen first, which deletes the copy of your vault on this computer. Then:

```
rm ~/.local/bin/coffer ~/.local/share/applications/coffer.desktop
rm ~/.local/share/icons/hicolor/scalable/apps/coffer.svg
rm -r ~/.local/share/licenses/coffer ~/.local/share/coffer ~/.config/coffer ~/.cache/coffer
```

`bw` is one more file, `~/.local/bin/bw`.

**What may break:** the private connection uses an option of `bw` that is not in Bitwarden's documentation (`bw serve --hostname fd+connected://…`), so an update of `bw` may change it. Coffer then says that `bw` did not open a private connection, and stops there. It never uses a network port instead.

## First start

1. Choose the server, and enter your email and master password. If your account asks for a code from an authenticator app, an email or a YubiKey, Coffer asks for it next.
2. If your account only has Duo or a passkey, or logs in by single sign-on, or `bw` refuses the login, choose "Use an API key". You find the key in Bitwarden's web vault, in the security settings.
3. Look around. **Editing is off** until you turn it on: press `g,`, then `Enter`, and choose "Turn editing on".

Coffer runs once. Starting it again brings its window to the front, as it was. If Hyprland doesn't allow that, the window asks for attention instead. If the running one doesn't answer within 5 seconds, the second start says so in the terminal and ends.

To try it with an invented vault and without `bw`, run `coffer --demo`. Any password but `wrong` opens it.

## Keys

`?` shows them in the app. If you stop in the middle of a command, such as after `g` or `y`, the terminal strip lists the keys that can follow after a second; where there is no strip, the bottom bar does. A number before a key repeats it, as in `5j`. The mouse works everywhere too.

| Moving | |
|---|---|
| `h` `l` | to the pane before or after |
| `j` `k`, `gg` `G`, `Ctrl+D` `Ctrl+U` | down and up, first and last, half a page |
| arrows, `Home` `End`, `Page Down` `Page Up` | the same |
| `Enter` | from the folders to the items, then to the item; on a field, a cursor inside its text |
| `gh` | to the folders and types, and back |
| `/`, `g/` | search here, search the whole vault; in the folders, `/` searches their names |
| `n` `N` | next, previous result |
| `Esc` | clear the search, or go back |

| Copying | |
|---|---|
| `yy` | what the cursor is on: a name, a folder or a field |
| `yp` `yu` `yt` `yn` | the password (or a card's number), username, one-time code, notes |
| `gr` | show or hide secrets |
| `gx`, `gX` | open the website; copy the password and open it |
| `v` `V` | on a field: select in its text, by characters or lines, then `y` |

| Changing items | |
|---|---|
| `i`, `o` | edit, new item |
| `m`, `s` | move to a folder, favourite on or off |
| `dd`, `u` | move to the trash, bring the last one back |
| `r` `D` | in the trash: restore, delete for ever |

| In the folders | |
|---|---|
| `o` `O` | new folder beside this one, inside it |
| `cw` | rename the folder, and its subfolders with it |
| `dd` | delete the folder; its items stay |

| In the form | |
|---|---|
| `Tab` `Shift+Tab` | next, previous field |
| `j` `k` | the same, after the last or before the first line of a note |
| `i` or `Enter` | type in the field, or show the choices |
| `h` `l`, `Space` | change a choice, flip a switch |
| `dd` | on a website or custom field: remove it |
| `:w` or `Ctrl+S`, `:q`, `:q!`, `:wq` | save, close, drop the changes, save and close |
| `p` `P` | paste after or before the cursor: what you copied elsewhere, or cut in the form since |
| `Ctrl+V` | paste from the system clipboard, also while typing; `Super+V`, `Ctrl+Shift+V` and `Shift+Insert` do the same |
| `Ctrl+Shift+C` | copy to the system clipboard |

Text fields know nvim's normal, insert and visual modes, with its usual motions, `d` `c` `y`, words, quotes and brackets (`ciw`, `di"`, `da(`), undo and `.`. There are no macros, marks or named registers.

| The rest | |
|---|---|
| `gs` | sync |
| `g,` | settings |
| `t` `T` | terminal strip on or off, effects on or off |
| `Ctrl+L` | lock |
| `Q` or `Ctrl+Q` | lock and quit |

## Settings and files

The settings (`g,`) are: editing, the minutes until it locks (15 at first), effects, and the terminal strip.

| | |
|---|---|
| `~/.config/coffer/settings.ini` | the settings, and the server and email of the last login |
| `~/.local/share/coffer/bw` | `bw`'s own data: your vault, encrypted. Separate from the official app and from any other `bw` you use |

## How secrets are handled

- The master password goes to `bw` through a pipe or the private connection, never on a command line, and is never stored. An API key is given to `bw` in the environment of that one login.
- The vault locks after 15 minutes in which nobody used the computer, when the screen locks, before sleep, and on quit. Closing the window quits, and asks first if there are unsaved changes. When you leave the desktop session or shut down, Coffer quits in the same way but doesn't ask, as the system wouldn't wait: unsaved changes are lost then.
- Unsaved changes in the form are kept through a lock, or if `bw` stops by itself, encrypted and only in memory. They come back when you unlock. If they can't be kept or brought back, Coffer says so.
- Secrets are dots until you show them, and always 12, so their length stays private. Items with master password re-prompt ask first.
- A copied secret is marked so that Omarchy's clipboard history leaves it out, and is cleared after 30 seconds, on lock and on quit, also while you work in another window. Notes and the text of custom fields count as secrets here, as anything may be in them. Usernames, websites, names and the other plain fields stay until you copy something else.
- Secrets are never written to logs, temporary files or error messages. Core dumps are off for Coffer and `bw`.
- If an item was changed elsewhere while you edited it, Coffer says so and asks which version to keep. It does not write over a newer one, but see the limits.

## Known limits

- **"Auto-fill on page load" is forgotten.** `bw` resets this choice of a login whenever the login is edited, moved or made a favourite. Coffer can't see or keep it.
- **A change made elsewhere can be missed if it came right after the version you are editing.** If another device changes the item within about a second after that version was saved (up to two seconds with Vaultwarden), the server doesn't count it as newer. Your save then replaces that change without asking, however much later you save, unless Coffer has synced in between.
- Attachments can't be opened or added. Items with attachments are shown without them.
- Items shared by an organisation can be viewed and copied, not changed. The contents of SSH keys can't be edited, and archived items can't be changed.
- Archived items need Bitwarden's premium. Without it, or once it has ended, `bw` doesn't list them, so Coffer can't show them, not even in the trash. They are still in your vault: look in Bitwarden's web vault.
- Without a connection you can read and copy, but not save.
- Quitting or logging out loses unsaved changes: they are never written to disk.
- If your login is revoked or expires, `bw` forgets the account, and nothing can be synced or saved until you have logged out and in again. Coffer tells you so. Unsaved changes don't survive that, not even over a lock, so copy what you need first.
- Coffer clears secrets as soon as it can, but Qt can't promise that every copy of one is wiped from memory.
- Accounts that need Duo, a passkey or single sign-on to log in must use the API key. If `bw` asks for anything else that Coffer doesn't know, the login stops and says so.
- One account at a time. No Sends, no import or export, no filling in of forms in the browser.

## Tests

`bin/test` needs no network and no `bw`. The live tests run the app over the real `bw`, against a [Vaultwarden](https://github.com/dani-garcia/vaultwarden) server of their own on this computer, with an invented user in a temporary folder:

```
cmake -B build-live -DCOFFER_LIVE_TESTS=ON
cmake --build build-live
tests/live/run-local build-live
```

They need `vaultwarden` (`sudo pacman -S vaultwarden`), `openssl` and `ss` (from `iproute2`), take about a minute, and never touch your vault. Run them after an update of `bw`.

## Licence

Coffer is free software under the [MIT licence](LICENSE). It started from the files of the Omarchy app templates (Omacut, Monologue and the other Omarchy apps), which are under the same licence.
