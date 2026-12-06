# Log

Newest first.

## 2026-12-06

### Notes site started

- Set up this site with MkDocs Material, published through GitHub Pages.
- Decided on rough notes for now, because the project will change a lot. Structure and formatting come later.
- The menu is built from the files, so a new note appears without any configuration.

### Desktop session test

- **Question:** can a command started over SSH reach the PC's real desktop? The game needs one, even when not rendering.
- **Method:** a temporary scheduled task with an interactive logon, started over SSH. It was removed after the test.
- **Verified:**
    - Plain SSH runs in session 0, with `UserInteractive` false.
    - The scheduled task ran in session 1, with `UserInteractive` true. It could see the 2560x1440 screen and was not elevated.
- **Not tested yet:** launching the game this way, debugging through it, and behavior when the PC is locked.
- The real helper is not built yet.

### Game files

- Copied the game to the Mac for static analysis, and made a clean backup on the PC.
- Copies verified by file count and SHA-256. Details in [TH14 reverse engineering](notes/th14-re.md).

### Mac and PC setup

- Connected the Mac to the PC over SSH on the local network, with key-only login.
- Tested commit, push and pull across both machines.
- Decisions and rejected options are in [Setup](notes/setup.md).
