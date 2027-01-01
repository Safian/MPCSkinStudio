# TUISkinDeck — User Manual

> **Alpha notice:** TUISkinDeck is currently in **alpha**. It runs and is usable, but not all features are complete yet and bugs may occur during use. Always back up your skins and projects before making changes — use at your own risk.

---

## Contents
1. [Quick Start & Platform Views](#1-quick-start--platform-views)
2. [Connect to your MPC (LAN / SSH)](#2-connect-to-your-mpc-lan--ssh)
3. [File Commander (MPC Files & Audio Preview)](#3-file-commander-mpc-files--audio-preview)
4. [Live Play Mode](#4-live-play-mode)
5. [Editing Skins, Layers & Q-Links](#5-editing-skins-layers--q-links)
6. [AI Agent (Optional)](#6-ai-agent-optional)
7. [Duplicate, Export & GitHub](#7-duplicate-export--github)
8. [Troubleshooting, Bug Reports & Diagnostic Log](#8-troubleshooting-bug-reports--diagnostic-log)
9. [Tutorials](#9-tutorials)

---

## 1. Quick Start & Platform Views

TUISkinDeck runs from one shared core on **macOS, Windows, Linux, iPhone, iPhone Duo, iPad, Android, and Web**.

| macOS Desktop | iPad Pro |
|---|---|
| ![macOS Dashboard](images/macos_dashboard.png) | ![iPad Dashboard](images/ipad_dashboard.png) |

| iPhone | iPhone Duo (Cover) | iPhone Duo (Editor) |
|---|---|---|
| ![iPhone Dashboard](images/iphone_dashboard.png) | ![iPhone Duo Dashboard](images/iphone_duo_cover_projects.png) | ![iPhone Duo Editor](images/iphone_duo_editor.png) |

You can check your installed app version at the bottom of the **Settings** dialog (`TUISkinDeck v0.1.0 (build 2)`):

| iPhone Settings | iPhone Duo Settings |
|---|---|
| ![iPhone Settings](images/iphone_settings.png) | ![iPhone Duo Settings](images/iphone_duo_settings.png) |

### Open or create a project
From the **Skin Editor** (**Projects**) screen, choose **+ Add** to start a new skin or import an existing one:

![Add Project on iPhone Duo](images/iphone_duo_add_project.png)
- **Import ZIP:** Opens an exported skin archive or a shared Studio `.zip` project.
- **Import TUI.json:** Opens a standalone layout file.
- **Import project folder** *(iPhone & desktop)*: Copies a native skin folder (with separate definitions, artwork, and `Q-Links.json`) into Studio while leaving the original files untouched.
- **Import from GitHub:** Pulls a skin folder directly from a public or private GitHub repository.
- **MPC backups:** Restores skins previously backed up from a connected MPC (works offline too).

Each project tile previews its first screen. Tap the preview or title to open it. Open **…** next to a project name to **Rename**, **Duplicate**, **Export**, or **Delete** it. Choose **Plugin settings** on native projects to supply parameter names.

---

## 2. Connect to your MPC (LAN / SSH)

You can connect Studio directly to an Akai MPC on the same local Wi-Fi/LAN to download skins, preview live, or push edited skins back to the hardware.

### Step-by-step connection
1. Turn on **Developer Mode** (SSH) on your MPC and make sure both your MPC and computer/phone are on the same local network.
2. Open the connection dialog from the **MPC status button** in the toolbar (or from **Projects → Connect** / **Editor menu → Connect to MPC…**).
3. Enter your MPC's **IP address**, **SSH username** (typically `root`), **Port** (`22`), and **password** (or tap **Use an SSH key file** for a private key up to `32 KB`).
4. Check **Remember SSH credentials on this device** if you want Studio to save them locally.
5. Tap **Connect**.

### Verifying the SSH fingerprint
- **First connection:** Studio displays the MPC's `SHA256:` SSH fingerprint. Compare it with your device and tap **Trust this fingerprint** to pin it.
- **If the fingerprint changed:** If you switched MPC units on the same IP, reset Developer Mode, or upgraded from an older Studio version, Studio warns you (`Update MPC fingerprint` or `MPC fingerprint changed`). Tap **Trust new fingerprint** only if you expect the change.

### Downloading & uploading skins
- Once connected, select an installed plugin skin target on your MPC to **download** it into Studio (this also imports its parameter metadata automatically).
- When uploading edits back to the MPC, Studio saves a backup copy on your device before replacing files on the hardware.

---

## 3. File Commander (MPC Files & Audio Preview)

Open **File Commander** from any connected MPC device card to browse, manage, transfer, and preview files on your MPC over SFTP (with automatic SSH fallback).

### Drives & default project folder
- **All mounted drives:** Automatically discovers real mounted MPC storage (NVMe, USB drives, SD Card, Internal) while hiding unmounted system placeholders.
- **Default project folder:** Opens directly in your user project folder (`MPC Documents/Projects`, `Projects`, or `MPC Documents`) when available.

### Commander menus, table & actions
- **Menu bar (`Files`, `Mark`, `View`, `Drives`):**
  - Switch between **Commander table** (sortable `Name`, `Ext`, `Size`, `Modified`, `<DIR>` columns) and **Compact list**.
  - Toggle **Show hidden files (`.*` / `._*`)** to hide or reveal macOS AppleDouble (`._*`) and dot-files.
  - Jump back to **User Projects folder** or **Rescan MPC drives** at any time.
- **Audio preview:** Tap the play button (or press `Space` / `F3`) on `.wav`, `.aiff`, `.mp3`, `.m4a`, `.flac`, or `.caf` files to stream and preview them on macOS and iOS.
- **Mobile saving & sharing:** On iPhone and iPad, tap **Save to Files…** to save single files or zipped multi-file/folder selections directly into the **Files** app (iCloud Drive / On My iPhone), or tap **Share…** to open the system share sheet.
- **Desktop & mobile shortcuts:**
  - **macOS / Desktop:** Dual-pane view (`Tab` switches panes), right-click context menu, `Backspace` (up one folder), `Esc` (clear selection / stop audio), `⌘A` (select all), `F3` Play, `F4` Edit, `F5` Download/Upload, `F6` Rename, `F7` New folder, `F8` Delete.
  - **Mobile:** Touch-friendly bottom action bar (`Play`, `Save`, `Copy`, `Ren`/`Move`, `New`, `Del`) and **long-press** any row to select or multi-select.

---

## 4. Live Play Mode

Tap **Play screen** (or **Live Play · fast skin UI** from the MPC session dialog) to test your skin interactively at up to 120 fps. Tap **Stop** to return to the editor.

### Phone layout & landscape full-screen
- **Portrait mode:** Shows a subtle **Rotate phone to landscape for full-screen Play** hint at the top.
- **Landscape mode:** Automatically hides the top controls (`Stop`, screen name, `LIVE CTRL`) so nothing blocks the knobs or graphs. Tap the small **`•••`** button in the top-right corner to reveal the controls for 4 seconds.

### Connection & data badges
The badge in the toolbar / Play HUD shows where values come from:
- **`LIVE` / `LIVE CTRL` (green):** Connected to your MPC. When **LIVE CTRL** is active:
  - Switching tabs/screens on the MPC automatically switches the screen in Studio.
  - Opening a modal list/popup on the MPC displays an **`MPC popup`** chip next to the screen name.
  - Dragging knobs or controls sends sampled touch input to the MPC over SSH.
- **`LOCAL`:** Tap the **`LIVE CTRL`** badge in Play mode to pause MPC sync and test the skin purely locally on your device.
- **`DUMMY` (amber):** Offline preview using project defaults or test values.

---

## 5. Editing Skins, Layers & Q-Links

### Navigation & layout modes
- **Edit** vs **Pan / Zoom:** Switch modes above the canvas. Use **Pan / Zoom** to inspect details without accidentally moving controls.
- **View options:** Toggle graphics/fixtures or preview options from the **View** menu.
- **Phones & tablets:** On phones, pull down (or tap) **Screens and Library** for the **Screens**, **Layers**, and **Library** tabs. Tap a control in portrait to open the compact Inspector below the canvas, or pull up **More properties** for the full Inspector.

### Screens, Layers & Controls
1. **Screens:** Expand a tab to view its screens. Use **+ Tab** to add a tab, or **+** beside a tab to add a screen.
2. **Layers:** Select elements in **Layers**, or use each row's menu to **hide** or **lock** it in the editor.
3. **Library & Shared components:** Drag controls onto the canvas. **Shared components** lists reusable definitions in the current skin.
   - Select an existing control and choose **Replace** in the library to swap its style while keeping compatible parameter bindings.
   - Drag a control onto a highlighted target to swap positions, or use **Match sizes** to copy the first selected control's size to other compatible controls.
4. **Add & copy controls:**
   - **Place element:** Previews the element, suggests a position, and lets you type exact **X**, **Y**, **Width**, and **Height** values.
   - **Touch and hold** a layer on mobile for quick actions: **Add UI** (places at the touch point), **Paste**, or **Send backward**.
   - On desktop, use **Ctrl+C / Ctrl+V** (or **⌘C / ⌘V** on Mac) to copy and paste layers inside the open project.

### Inspector & Components
- **This instance vs All instances:** Choose **This instance** to detach a selected component into its own definition, or **All instances** to update every copy sharing that definition.
- **Component parts & labels:** Edit caption/value font sizes, alignment, or label position inside a component. **Fit to text** keeps the top-left corner and resizes the label frame to fit the current text.
- **Link matching dials:** Connects independent dials on the screen so they share the same visual design while keeping their own positions and parameters.
- **Numeric fields:** Tap once to select the whole number, tap again to place the cursor.

### Q-Links & Preview values
- **Q-Links:** Choose **1 – 8** or **9 – 16** below the canvas (or in the properties panel on small screens) to view physical Q-Link banks. Select a bound control and tap a free slot to assign it.
- **Dummy preview values:** In **Inspector → Dummy values · project**, edit **Value** and tap **Apply dummy value**, or tap **Rand** (or **… → Rand · dummy values** for the whole screen). Dummy edits never modify your MPC preset or exported geometry. Choose **… → Follow MPC** to resume live MPC readings.

---

## 6. AI Agent (Optional)

Close any open panel on a phone to reveal the **AI Agent** button at the lower right.

### Provider setup
- Open **AI settings → Default agent** to pick a configured provider (Claude, Gemini, OpenAI, local model, or on-device **Apple Intelligence** when ready).
- Paste an API key under **API key provider** and save. Use **Test saved providers** to verify keys and model availability.
- Use **Agent instructions** to set your preferred language, visual style, and explanation format.

### Designing with the Agent
- **Dock & persistence:** The panel docks below the editor in portrait and beside it on wide displays; use **Expand Agent** for more space. Chat history is saved per project on your device (never exported inside skins). Use **Agent actions → New chat** to clear the conversation while keeping your canvas and Undo history.
- **Multi-step redesigns:** Ask for a redesign to run Designer, Architect, and Developer in sequence (**Agent actions → Agent steps** shows models and effort levels).
- **Applying & reviewing drafts:**
  - **Apply draft:** Applies edits immediately (use **Undo** to revert any draft in one step).
  - **Apply + review:** Sends the open screen and concept to the provider for layout/label review.
  - **Apply + local review:** Runs fast on-device pixel checks.
  - **Build on screen:** Converts a concept image in chat into editable layers on the active screen.
- **Project-wide finishes & repairs:**
  - Open a screen with a finished background and ask the Agent to apply it across screens without an image.
  - Ask the Agent to restyle dials, buttons, and frames across a compatible Studio skin.
  - Use **Agent actions → Smooth dial edges** to preview and clean up translucent dial rims locally (sends no AI request).

### Voice dictation & Siri
- Tap the microphone beside the Agent button (iOS, Android, macOS) to dictate requests, edit the transcript, and tap **Use text**.
- On Apple devices, say **“Siri, create a label in MPC Editor”** (or run the **Create Label** Shortcut) while a screen is open, speak the label text, and confirm **Add label**.

---

## 7. Duplicate, Export & GitHub

### Duplicate & Studio ZIP
- **Duplicate (`… → Duplicate`):** Creates an independent copy of the skin, images, Q-Links, theme, and parameter settings with a fresh chat and Undo history.
- **Share / Save editable Studio ZIP:** Exports a full editable project archive to move between Studio installations. See [Open a shared project](../delivery.md#exchange-projects).

### Export a plugin skin
Choose **Export** (in the editor menu on phones):
- **ZIP archive:** Generates a package you can extract into your plugin (`Plugin Skins/` for plugin runtime, `skin/` for native sources, or modular format for split tab/screen sources). Extract modular ZIPs into a clean folder.
- **Plugin project** *(desktop)*: Updates an existing plugin folder directly after showing file counts and requesting confirmation. Back up or commit changes first.
- Plugin export requires a complete layout with Q-Link assignments. See [supported layouts](../workflows.md), [preview](../preview.md), [project storage](../project-contract.md), and [release checks](../delivery.md).

### Exchange skins with GitHub
- **Import (`Projects → Add → Import from GitHub`):** Enter a repo URL or `owner/repository` and an optional branch/tag/commit. Add a **Contents: Read** token only for private repositories (tokens are never saved in the project).
- **Export (`Export → Export to GitHub`):** Verify the prefilled repo, folder, and branch (replace tags/commits with a branch name). Requires a token with **Contents: Read and write** (plus **Pull requests: Read and write** if you enable **Open a pull request**). **Create branch** creates a new branch without modifying the base branch.

---

## 8. Troubleshooting, Bug Reports & Diagnostic Log

### In-app Diagnostic Log
If something goes wrong during skin import, live Play sync, or SSH connection, open the built-in ring-buffer **Diagnostic Log** (via the **Log** button in the **Connect to MPC** dialog or the log icon in the Play/Live bar) to view timestamps, timings, and errors, and copy them with one tap.

### Reporting an issue
Tap the **bug icon** in the toolbar (or beside **Screens and Library** on phones). Studio captures a screenshot before opening the report form so you can save a local draft, export a report bundle, or open the GitHub issue page (on iOS/macOS the screenshot is copied to your clipboard for pasting; on other platforms use **Save PNG**).

### Common issues
- **MPC won't connect:** Confirm Developer Mode is enabled on the MPC, both devices are on the same LAN/subnet, and the IP/credentials are correct.
- **`The saved fingerprint differs`:** Your MPC's SSH key changed or upgraded to `SHA256:`. Tap **Connect** and approve **Trust new fingerprint** if expected.
- **Controls show blank or outdated values in Play mode:** Check whether the top badge is set to **LOCAL** or **DUMMY**; tap **LOCAL** or choose **… → Follow MPC** to resume live readings, or use **… → Rand · dummy values** for offline testing.

---

## 9. Tutorials

- [Personal dashboard and parameter catalogue](dashboard.md)
- [Refactor an existing TUI](refactor.md)
- [Skin variants and missing artwork repair](variations.md)
