# Installing Skatter

Skatter runs on:

- **Windows 10 and 11** (64-bit): **VST3**
- **macOS 11 (Big Sur) or newer**, Intel and Apple Silicon: **VST3** and
  **AU** (Audio Unit, used by Logic Pro and GarageBand)

On Windows you copy the plugin from a `.zip` file into the right folder. On
macOS there's an installer (`.pkg`), or a `.zip` file if you'd rather place the
files yourself. This guide walks through each.

## Windows

1. Unzip the download. You should see a folder named `Skatter.vst3`.
2. Copy the whole `Skatter.vst3` folder into:
   ```
   C:\Program Files\Common Files\VST3\
   ```
   You'll need administrator rights to copy into this folder — if Windows
   asks for permission, allow it.
3. Open your DAW and rescan your plugins if it doesn't pick up Skatter
   automatically (usually somewhere under Options/Preferences → Manage
   Plugins → Rescan or Verify).

To uninstall, delete the `Skatter.vst3` folder from the same place.

## macOS

### Installer (recommended)

1. Double-click `Skatter-<version>-macOS.pkg`.
2. Skatter isn't signed by Apple yet, so the first time macOS says it can't
   check the developer. Click **Done** (not "Move to Trash"), then open
   **System Settings → Privacy & Security**, scroll down to the message about
   Skatter and click **Open Anyway**. Confirm with your password.
3. Click through the installer. It puts the VST3 and the Audio Unit (AU) in
   `/Library/Audio/Plug-Ins/` and refreshes the Mac's plug-in list. No
   Terminal needed.
4. Open your DAW and rescan plugins. In **Ableton Live**: **Settings →
   Plug-Ins**, turn on **Use Audio Units v2** and/or **Use VST3 Plug-In
   System Folders**, then click **Rescan**. In **Logic Pro**, Skatter appears
   under **Audio Units → SkeptikAudio** after Logic checks it at startup.

To uninstall, delete `Skatter.vst3` from `/Library/Audio/Plug-Ins/VST3/` and
`Skatter.component` from `/Library/Audio/Plug-Ins/Components/`.

### Manual install (zip)

1. Unzip `Skatter-<version>-macOS-VST3-AU.zip`. You'll see `Skatter.vst3` and
   `Skatter.component`.
2. In Finder, choose **Go → Go to Folder…**, type
   `/Library/Audio/Plug-Ins/` and press Return.
3. Copy `Skatter.vst3` into the **VST3** folder and `Skatter.component` into
   the **Components** folder (confirm with your password).
4. Open **Terminal** (Applications → Utilities), paste this, press Return and
   type your password (it stays invisible while typing):
   ```
   sudo xattr -dr com.apple.quarantine /Library/Audio/Plug-Ins/VST3/Skatter.vst3 /Library/Audio/Plug-Ins/Components/Skatter.component; killall -9 AudioComponentRegistrar
   ```
5. Rescan in your DAW as in step 4 above.

## If something goes wrong

**Windows shows a warning about an unknown publisher.** Skatter isn't
digitally signed yet, so Windows is being cautious about software it
doesn't recognise. The plugin itself is safe. If a warning appears, choose
**More info → Run anyway**.

**Your DAW doesn't load it, or it says the file is blocked.** Windows marks
files from the internet as "blocked". Right-click the downloaded `.zip`
**before** unzipping → **Properties** → tick **Unblock** at the bottom →
**OK**, then unzip and copy again. If it still won't load, check your
antivirus settings and allow the plugin folder.

**The plugin window opens but stays completely blank.** Your system is
missing the Microsoft Edge WebView2 Runtime, which Skatter's interface runs
on. Most up-to-date Windows 10/11 machines already have it. If not, install
it free from Microsoft here, then reopen the plugin:
https://go.microsoft.com/fwlink/p/?LinkId=2124703

**Mac: Ableton says "This Audio Unit v2 plug-in could not be opened", or
your DAW doesn't list Skatter.** Usually macOS is still blocking it. Make sure
there's only one copy of Skatter (delete extra copies in Downloads or in
`~/Library/Audio/Plug-Ins/`), install again with the `.pkg`, then quit and
reopen the DAW. In Ableton, hold **Option** while clicking **Rescan** to
force a full rescan.

## Still stuck?

Contact Skeptik Audio and we'll help you get it running, or open an issue at
https://github.com/SkeptikAudio/Skatter/issues.

## License

Skatter is free and open source software under the GNU Affero General Public
License v3.0 (see `LICENSE`), provided without warranty. Third-party licences
are in `THIRD_PARTY_NOTICES.txt`.
