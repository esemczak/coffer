# Coffer: a Bitwarden client for Omarchy

Status: approved by the owner on 2026-12-31. "Coffer" is a working name.

## Why

The official Bitwarden desktop app looks out of place and copes badly with different window sizes, above all as a column in Hyprland's scrolling layout. The owner organises their vault with folders and item types, so a search-and-copy popup is not enough. They want to drive it with nvim motions.

It succeeds if it replaces the official desktop app for daily use, including editing, at any column width.

## Goals

- Full editing from the first version: create, edit, move, favourite, trash and restore logins, secure notes, cards and identities; permanently delete from the trash; create, rename and delete folders.
- Folders and item types as the main way to get around, plus search.
- A layout that follows the window's width.
- Nvim motions in lists and in text fields.
- Follows the Omarchy theme, live.

## Non-goals

- Attachments, Sends, organisation administration, browser autofill, creating or using passkeys, importing and exporting.
- Several accounts at once.
- Replacing the browser extension.

Items that hold attachments, passkeys or belong to an organisation are still shown. SSH keys are read-only in the first version (view and copy, move, favourite, trash).

## Must never happen

- An edit silently overwrites a newer change or drops data the app does not show.
- A secret reaches a log, a command line, a temporary file, or the clipboard history.
- Our code encrypts or decrypts vault data itself, except an unsaved draft over a lock: in memory only, with OpenSSL.
- Another program can use our connection to the unlocked vault.

## Approaches considered

1. **The official `bw` command-line tool, running in the background (chosen by the owner).** Bitwarden maintains encryption, login and sync. Costs about 200 MB of memory and one extra process.
2. **Extend `rbw`.** Light, but it cannot create notes, move items or change usernames and URLs; we would write encryption-side code.
3. **Talk to Bitwarden's servers directly.** Most control, most risk: all cryptography, login and sync would be ours.

A prototype in the Blood language was used to try the layout, then deleted. The owner chose Qt for the real app.

## What was tested

Tested on 2026-12-31 with a fake user on a local Vaultwarden 1.37.5 server, not on Bitwarden's own servers.

| Checked | Arch `bw` 2026.2.0 on Node 26 | Official standalone `bw` 2026.11.2 |
|---|---|---|
| Private connection, no network port open | Yes | Yes |
| Create, edit, move, favourite: login, note, card, identity, SSH key | Yes | Yes |
| Trash, restore, delete forever; folder create, rename, delete | Yes | Yes |
| Stale save refused by the server | Yes | Yes |
| Typical save | about 110 ms | about 5 to 10 ms |

`tests/live/check_bw.py` then passed in full on Bitwarden's own US server with the standalone `bw` 2026.11.2 and an empty test account. Saves took about 350 ms there, so the window shows when a save is running and never blocks.

Findings the build must respect:

- `bw serve --hostname fd+connected://N` serves HTTP over one inherited socket. It needs a logged-in account, and requests need `Host: localhost:8087`. This mode is in the source but not in Bitwarden's documentation, so a later version could change it.
- **Conflicts:** a save carries the item's `revisionDate`, and the server refuses it with status 400 and "out of date" (the rest of the wording differs between servers) if the item has changed since. Always send back the `revisionDate` that came with the copy being edited.
- **After a save, use the item in the reply.** Re-reading within about 100 ms can return the old version.
- A save replaces the whole item. Start from the full JSON received, change only edited fields, and send everything else back untouched, including fields we do not recognise.
- Unset fields may be `null` or missing altogether.
- `bw` can take about 2 seconds to exit after the socket closes, so end it explicitly.

## How it is built

An Omarchy app from the `omarchy-make-app` scaffold: C++ and Qt Quick, in `~/Work/coffer`. Besides Qt it uses the Wayland client library, for idling, and OpenSSL's libcrypto, for a draft kept over a lock.

| Part | Job |
|---|---|
| `BwProcess` | Starts `bw`, owns the private socket, ends it on quit |
| `BwClient` | One request at a time over that socket; asynchronous, typed results and errors |
| `Vault` | Items, folders, filters, search, trash; the only part that saves |
| `Draft` | One item being edited: original JSON, changes, whether it is unsaved |
| `SealedDraft` | An unsaved draft while locked: encrypted, in memory only |
| `Session` | Login, unlock, lock, idle timer |
| `OneInstance` | One Coffer for each data folder; a second start brings the first forward |
| `EndSignals` | SIGTERM, SIGHUP and SIGINT as a request to quit |
| `Clipboard` | Copies, marks secrets as passwords, clears them |
| `VimText` | The text-editing state machine, with no user interface in it |
| `ListKeys` | Counts, multi-key commands and motions for lists |
| QML | Layout and display only |

`BwClient` sits behind an interface so tests can use a fake.

### Installing `bw`

Arch's `bitwarden-cli` package depends on Node 22 and conflicts with the installed Node 26, so it is not used. `bin/get-bw` installs Bitwarden's own open-source build from their GitHub releases into `~/.local/bin`, after checking its checksum. It takes the newest release that is at least a week old; no version is pinned, and running it again updates. The owner chose this over the AUR package and over building from source. At start the app checks that the private connection works; if not, it says so and stops. It never falls back to a network port.

## Layout

Widths are the window's, in logical pixels.

| Width | Shown |
|---|---|
| 980 or more | Folders and types, items, details |
| 580 to 979 | Items and details; folders in a drawer |
| Under 580 | One at a time: folders, items, details |

It must work down to 360 wide. Selection, scroll position and an unsaved edit survive any resize. The sidebar holds All items, Favourites, folders, No folder, types and Trash, with counts. Editing happens in the details pane.

The keyboard starts in the item list. Where all three panes show and there are no items, it starts in the folder list, and moves to the items if the first sync brings some before any key or click.

## Keys

### Lists and panes

| Keys | Action |
|---|---|
| `h` `l` | Previous or next pane |
| `j` `k`, `gg` `G`, `Ctrl+D` `Ctrl+U`, counts | Move |
| Arrow keys, `Home` `End`, `Page Down` `Page Up` | The same as `h` `j` `k` `l`, `gg` `G`, `Ctrl+D` `Ctrl+U`, counts included |
| `/`, then `n` `N` | Search, next and previous result |
| `Enter` | From the folders to the items, from the items to the details |
| `yy` | Copy what is under the cursor (see Copying) |
| `yp` `yu` `yt` `yn` | From any pane, copy the item's password (card number for cards), username, one-time code, notes |
| `gr` | Show or hide secrets |
| `gh` | Folder drawer |
| `o` | New item, in the current folder and type |
| `i` | Edit |
| `m` | Move to folder, chosen from a list that filters as you type |
| `s` | Favourite on or off |
| `dd`, `u` | Move to trash, undo that |
| `r` / `D` in Trash | Restore / delete forever, after asking |
| `/` in the sidebar | Search folders |
| `o` `O` in the sidebar | New folder beside the current one, or inside it |
| `cw` `dd` in the sidebar | Rename or delete folder; deleting asks first and keeps the items |
| `gs` / `Ctrl+L` | Sync / lock |
| `t` / `T` | Show or hide the terminal strip / turn effects on or off |
| `?` | All keys |

**Opening a folder or type** (owner's request): each opens as the cursor comes to it in the folder list, by any movement, and the keyboard stays there. A type reached by key is that of the whole vault. A click on a type narrows the open folder instead, and one more click lets it go, with the cursor back on the folder. Coming back to the folder list puts the cursor on what is open, or on the folder if that is narrowed. An item search goes on in each place.

`Enter` goes on to the items and never changes what is listed. Where all three panes show and there are none, the keyboard stays in the folder list. A click there leaves the keyboard in the folder list too, so `j` and `k` go on from the clicked row; where the folder list covers the items, a click goes on to them. So does narrowing the window until it covers them, unless the person went to the folder list or moved in it by key.

**An empty item list:** keys that move or open say in the bottom bar that nothing is here and that `h` goes to the folders. Until the vault has been read, they say that instead, or why it could not be.

**Search:** results filter while typing. `Enter` and `Esc` both leave the field, keep the results and put the keyboard in the item list. `Esc` in the list then clears the search. Search covers name, username, URLs and notes, never passwords or hidden fields, nor the notes of an item with master password re-prompt.

**Folders** (owner's request for search): `/` in the sidebar filters folders by name, ignoring case and accents, and shows a match's parent folders so its place is clear. Typing opens nothing. `Enter` and `Esc` leave the field and open the folder that was found, `n` and `N` the next and previous one, and `Esc` in the list then clears the search. A click elsewhere leaves the field and opens nothing. The folder list in `m` filters the same way, starts in its text field, and offers "No folder" and, when nothing has that exact name, "Create". Bitwarden stores a subfolder only as a name such as `Work/Servers`, so renaming a folder also renames its subfolders, one save each. If one fails, the app stops, says which were renamed, and offers to continue.

**In the details pane** (builder's call), `j` and `k` move between fields, scrolling as needed, and long notes scroll with `Ctrl+D` and `Ctrl+U`. 

**Copying** (owner's request: anything under the cursor can be copied):
- In the details pane, `yy` copies the focused field, whatever it is: the title, a URL, custom field, card code, identity field, folder, note or SSH key. A hidden secret can be copied without showing it.
- `Enter` on a field puts a text cursor inside it, and `v` or `V` does so with a selection started. All motions and text objects from "Text fields" work there, so `yiw`, `y$`, `yi"` or a selection and `y` copy just that part. The text cannot be changed. `Esc` goes back to the fields. Entering a hidden secret shows it, after the re-prompt if the item has one, and leaving hides it again.
- `yy` copies the line under the cursor, as in nvim, and never something else in its place. In the item list that is the item's name, in the sidebar the folder's name, among the fields the whole field with all its lines, and inside a field's text the current line. The password has its own key, `yp`.
- Text goes to the clipboard without the line break nvim adds after a whole line, so pasting never submits a form.
- Here `y` always goes to the system clipboard. All or part of a secret is marked and cleared like any secret. So are notes and text custom fields, whatever the item: they are shown, but may hold recovery codes or PINs. Other text is copied normally and stays.
- What was copied flashes briefly, as in nvim.

**Opening a website** (owner's request): `gx` works in the item list and the details pane. It opens the focused URL, or the item's first URL if none is focused, in the default browser. An address saved without a scheme, such as `github.com`, opens as `https`. Anything other than `http` and `https` is refused, and so is a regular-expression match rule. An item with no website says so.

`gX` does the same and also copies the password, with the usual marking and 30 second clearing. It copies first, because a window may only set the clipboard while it has the keyboard. If the address is missing or refused, nothing is copied. If there is no password, the website still opens and the app says so. An item with master-password re-prompt asks before either happens.

### Text fields

Normal, insert and visual (character and line) modes, with the mode shown. A form opens in normal mode; `Tab` and `Shift+Tab` move between fields in any mode, and in normal mode `j` does so from a field's last line and `k` from its first (owner's request: a note is passed line by line, and entered on its last line from below).

- Motions: `h j k l w b e W B E 0 ^ $ gg G f F t T ; ,` and counts.
- Operators: `d c y` with motions, `iw aw i" a" i( a(`, `dd cc yy D C x r s ~ J p P u Ctrl+R .`
- Insert: `i a I A o O`.
- `:w` or `Ctrl+S` saves, `:q` closes, `:q!` discards, `:wq` does both.

In the form (builder's call), a hidden secret stays dots when the cursor passes; `Enter` or `i` shows it and puts the text cursor in, and `gr` shows all. On a row without a text, `h` `l` change a choice, `Enter` lists its options, `Space` flips a switch, and `dd` removes the website or custom field. `Esc` never closes the form.

No macros, named registers, marks, plugins or reading of the nvim config. Text yanked or deleted inside a form stays in the app, and `Ctrl+Shift+C` copies to the system clipboard. `p` and `P` put in whichever is newer, that text or the system clipboard's (owner's request). `Ctrl+V`, which Omarchy's `Super+V` sends, `Ctrl+Shift+V` and `Shift+Insert` always paste the system clipboard, in any mode. On a hidden secret all of these open it first, as `Enter` does. The search field is a plain field without modes.

The mouse works everywhere.

## Look

The owner chose this from an animated mockup: a terminal look with a movie-hacker streak.

- Monospace throughout, thin lines, square corners, no cards and no website icons. All colours come from the live Omarchy theme; the accent marks the selection and the focused pane.
- **Unlocking:** full screen. Text pours down, 16 cells lock one by one, "ACCESS GRANTED" slams in, and the vault assembles row by row. It covers the real unlock and finishes only when the vault is open. A wrong password gives a red "ACCESS DENIED" with a shake, and the plain message.
- **Locking:** names turn to noise and the picture collapses to a line, like an old television.
- **Terminal strip** along the bottom, 580 wide and 420 high and up: a log that reacts to real events, a wireframe globe that spins after an event and comes to rest, the clipboard countdown, and a pizza eaten slice by slice during a sync. In a smaller window only the countdown stays, in the bottom bar.
- **Half-typed commands** (owner's request): when the next key of a command such as `g` or `y` has not come for a second, the strip lists the keys that can follow here and what they do, in columns as `ls` prints them. It lists them once, and the command still waits. A count alone lists nothing. Where there is no strip, the bottom bar lists them. Inside a text there is no list.
- Revealed secrets settle character by character; titles do so briefly when the selection moves.

Rules:
- **Never in the way.** Keys work during every effect, and any key skips a full-screen one. `T` turns all effects off, and the choice is remembered.
- **Never a secret in the terminal:** only jokes, counts, the names of items and folders, and Bitwarden's own names for fields. A custom field's name is free text and may be telling, so the log only says "Custom field". The countdown and the bottom bar do name it, as they must say plainly what is on the clipboard. All of it is emptied on lock.
- Hidden secrets always show 12 dots, so their length stays private.
- Locking takes effect at once. The effect plays over noise, never over real contents, and is skipped when the screen locks or the computer sleeps.
- Errors, conflicts, questions and labels use plain words. Jokes live only in the terminal and the full-screen effects.
- Nothing animates at rest, apart from the text cursor, the countdown of a revealed one-time code, once a second, and the lock screen's background, which comes to rest 30 seconds after the last key or mouse move. In a window that is not active only the code goes on: it stays readable, counts down and is renewed, so it can be typed into the window beside it. In a hidden or minimised one nothing runs; the code is taken away, and asked for anew on return.

## Editing and saving

- Logins: name, username, password with generator, several URLs with match type, one-time-code secret, custom fields, notes, folder, favourite. Notes, cards and identities: all their standard fields, plus custom fields.
- Nothing is saved until asked. Leaving an unsaved draft asks: save, discard or stay.
- Opening an item for editing syncs first when online. Until the form is there, `Esc` gives it up and `Ctrl+L` locks. Every other key is dropped, as it was meant for the form.
- **On a conflict:** keep the draft, fetch the server's version, list the fields that differ, and offer to keep mine, take theirs, or choose per field. The result is saved against the new revision date.
- If a save fails or its outcome is unknown, keep the draft, sync, and compare before offering to retry. Never retry a create automatically.
- Offline: read and copy only. Drafts stay open.
- **A login that was revoked or has expired:** `bw` words it as the server does, then forgets the account by itself, takes every later sync for done, and gives no usable answer but its status. So after anything that failed Coffer asks `GET /status`; "unauthenticated" means a new login is needed. It says so, and in a form also that this loses the unsaved changes. After an edit refused with 401 it syncs first, as `bw` notices only then. If syncing fails again and again without that, the message mentions the login as a possible cause.

## Special items (builder's calls)

- **Master password re-prompt:** honoured. Showing, copying a secret, editing or deleting such an item asks for the master password first, once each time the item is opened. The check is `POST /unlock` while unlocked: a wrong password is refused and the vault stays open. On such an item the notes and every custom field with a value are secrets too, like a password: dots until shown, asked for before showing or copying, cleared from the clipboard, and left out of search. Its name, username and websites are not, nor is a linked field, which only names another. In the item list such a card goes without its last four digits, also once the password was given: they are part of its number. If the item changes or goes away elsewhere meanwhile, an open text or question about it ends. The question's panel then stays without its field, says why, and takes every key until Enter or Esc closes it, so the rest of a password never becomes commands.
- **Archived items:** left out of All items and shown under an Archive entry, which appears only if there are any. They can be viewed and copied. Archiving is not in the first version.
- **Nested folders:** Bitwarden stores nesting in the name (`Work/Servers`). They are shown indented, without collapsing. Renaming a folder takes its subfolders along (see Keys). Deleting affects only that folder, and the app says so if it has subfolders.

## Login, locking and secrets

- First run: email, master password, server (Bitwarden US, EU or a custom address), and a two-step code from an authenticator app, email or YubiKey. Accounts using only passkeys, Duo or single sign-on, and any login `bw` refuses, use the API key route. A question of `bw` that Coffer doesn't know ends the login with that advice, without repeating the question. For single sign-on `bw` asks nothing and waits for a browser, so the message after the time limit names it.
- `bw` keeps its data in Coffer's own folder, separate from the official app and `rbw`.
- One Coffer runs for each data folder, as two would lock, log out and save past each other. The kernel holds the lock, on the folder itself, so it goes with the process however that ends, and no `bw` starts before it is held. A second start hands the launcher's activation token to the first, over a socket in `XDG_RUNTIME_DIR` that is this user's only and takes nothing but "come forward". The first one's window comes to the front, or asks for attention if the compositor refuses, and nothing in it changes. A second start that gets no answer within 5 seconds says so in the terminal and ends with an error. It never runs beside the first; if that one is quitting, it waits and takes over. `--demo` has no data and isn't limited.
- The master password goes to `bw` over the private socket to unlock, and never on a command line. For `bw login`, pass it through an inherited pipe if that works, otherwise that one process's environment. It is never stored.
- Locks after 15 minutes idle, on screen lock and on sleep, and on quit. The time is a setting. A lock takes effect at once: it never waits or asks, not even during a save.
- SIGTERM, SIGHUP and SIGINT quit as closing the window does, with the copied secret and `bw` gone, but without a question. A second one ends Coffer at once, and `bw` with it.
- An unsaved draft survives a lock, and `bw` stopping unexpectedly, encrypted and only in memory. Its form comes back after the next unlock as it was, with secrets hidden. A save cut off by either is in doubt, like any save without an answer. Encryption is OpenSSL's: AES-256-GCM, with a key made by scrypt from the master password and a new salt at each unlock, and wiped at the lock. A key still being made then can't be stopped: it and the password go once scrypt is done, about a quarter of a second later. This is the one thing Coffer encrypts itself; it never leaves the app. It is bound to the account and server that `bw` names after each unlock (the user's id and the server's address in `GET /status`), as another account can have the same password: in another one it is dropped and that is said, and if `bw` doesn't tell, it goes on waiting. If the draft can't be encrypted at the lock, it is dropped and that is said. If the key can't be made at an unlock, for lack of memory say, the draft goes on waiting, and locking and unlocking tries again; with nothing waiting, it is said that a lock would lose changes. If the key is made but doesn't open it, because the master password was changed, the draft is dropped and that is said. Logging out and quitting drop it too; closing the window asks first.
- Secrets are hidden until shown, and hidden again on leaving the item.
- Copied secrets carry `x-kde-passwordManagerHint: secret`, which Omarchy's clipboard history already honours, and are cleared after 30 seconds if still on the clipboard. Wayland lets a compositor refuse a clear from a window without the keyboard, so Coffer first empties what it hands out: every paste is answered by Coffer itself, and after that with nothing. A program that took a copy before keeps it.
- Core dumps are turned off for the app and `bw`. Qt cannot promise that every copy of a secret is wiped from memory; this is a known limit.

## Testing

- `VimText`, `ListKeys`, `Draft` and conflict handling: ordinary unit tests.
- The real window against a fake `BwClient`, at 360, 460, 700 and 1420 wide.
- A separate suite runs the real `bw` against a local Vaultwarden with a fake user. It repeats every check in the table above, plus: unknown fields, passkeys and password history survive an edit.
- Before use with the owner's vault: the same edits by hand in the app, on the owner's separate test account on Bitwarden's own servers.
- The first run on the real vault is read-only, until the owner turns editing on.

## Order of work

1. Connection, login, unlock, lock.
2. Browsing, search, copying, the three layouts, list keys.
3. `VimText` and the edit form.
4. Saving, conflicts, trash, folders.
5. Checks on a Bitwarden test account, then the real vault.

It is ready for daily use only after all five.

## Release (builder's call)

Installed for one user, with no package. The source is public under the MIT licence. It follows the scaffold, including its translation files, but ships in English. The name must be final before scaffolding.

## Decided by the owner

- **Organisation items** are view and copy only in the first version.
- **A folder and a type work together.** Pick a folder, then narrow it by clicking a type. Search covers the current selection; `g/` searches the whole vault (key: builder's call).
- **Closing the window locks the vault and quits.** Idle means nobody using the computer for 15 minutes, taken from the compositor's idle notification.

## Left to the builder

Visual details within Omarchy's app conventions, wording, icon, exact spacing, error text, and the internal shape of each part.
