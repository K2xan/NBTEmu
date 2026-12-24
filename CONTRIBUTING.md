# Problems and contributions

## Reporting a problem

Open an issue and say what you did, what you expected and what happened. Attach a log:

- **The window is open**, also when the head unit stays on "loading": press **Make log** at the bottom left and attach the zip file from the folder `logs`.
- **The window does not open:** the text of the error message.
- **The setup stops:** the text in the setup window.

The log contains the NBTemu version, your Windows version and processor. User name, computer name and VINs are taken out of the texts. Look through the file before you
post it: it can still contain names of folders and USB sticks, and `window.png` shows what was on the screen.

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
