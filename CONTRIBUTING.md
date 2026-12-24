# Problems and contributions

## Reporting a problem

Open an issue and say what you did, what you expected and what happened. Useful files, all in the NBTemu folder:

| Problem | Files |
|---|---|
| The setup stops | the text in the setup window |
| The head unit stays on "loading" | `runner\live\stuck.txt` if it exists, and `runner\live\console.log` |
| Anything else in the window | `runner\live\console.log`, `runner\live\nbtemu-host.log` |

Please add your Windows version and processor. Read the files before you post them: they can contain folder names and Wi-Fi or computer names from your PC.

## Never post or commit

- BMW files, or anything taken out of them: firmware, graphics, disk images, boot images, `kombi/data`
- activation codes (FSC), VINs, private keys
- maps

`.gitignore` only lets the project's own files through. Do not force other files in with `git add -f`.

## Changes

- Changes that get around BMW's activation codes or signature checks are not accepted.
- The cluster and the HUD are drawn by BMW's own software. Changes that replace it with imitated graphics are not accepted.
- Say how you tested the change: with the full emulator, or only a part of it.
- By contributing you agree that your change is published under the GNU GPL version 3, like the rest of the project.

`tools/setup/release.py OUTDIR` makes the source folder and the ready-to-use folder, and checks both for BMW content and personal data.
