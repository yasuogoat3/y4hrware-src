# Y4hrware User Guide

Y4hrware is a Windows desktop suite for Roblox settings, server tools,
macros, replay capture, and clip management. It includes the main Y4hrware
application and the dedicated Y4hrware Clips library.

This guide covers the main features and workflows. Interface labels are shown
as they appear in the application.

## Getting started

Open Y4hrware and sign in with a license key if prompted. Available features
depend on the role assigned to the key. Use the sidebar to open a section, or
press `Ctrl+K` and use **Find anything** to search for a feature. The **Home**
page provides an overview of application status and active features.

Customize the sidebar from **Settings**, including its position, appearance,
and tab order. If a feature is missing, check **Module Manager** to confirm its
module is enabled. Some sections and commands require a particular license
role.

## Community activity leaderboard

The **Community leaderboard** on the Home page shows rankings for the last 7
or 30 days, separately for Y4hrware and Y4hrware Clips. Rankings are ordered
by points earned for active days, estimated active time and successful product
actions: 10 points per active day and 1 point per 10 scored minutes. Y4hrware
adds 2 points per successful Fast Flag application and 1 per macro launch;
Clips adds 5 per replay saved, 2 per import and 3 per share. Scored time is
capped at 6 hours per day, and daily action caps limit grinding. The app shows
each player's score breakdown next to their username. Activity time is
inferred from license heartbeats and is not a precise measure of interaction
time.

The leaderboard uses the username attached to your license and is available
to signed-in users. Usage is stored as daily aggregate totals for up to 90
days. Clip names, recordings, macro contents, Fast Flag values, and managed
files are not part of the leaderboard data. See [PRIVACY.md](./PRIVACY.md) for
details.

## Roblox settings

### Fast Flags

Open **Fast Flags** from the sidebar or through **Find anything**. Search the
table, add flags manually, or use **Flag Creator** to browse the available
offset catalog. Edit values in the table and choose **Apply** to send the
configuration to the memory injector. The injector checks that its offsets
match the running Roblox build; refresh offsets after Roblox updates.

Use the import and export controls to transfer a configuration. Fast Flag
presets can be saved in **Presets** and applied again later. **Import files**
can create presets from multiple JSON or TXT files; review the names and
contents before applying them.

#### Fast Flag Creator

**Flag Creator** is available to all licensed users. Search and filter the catalog,
select a flag, review its available metadata, and enter a value of the
appropriate type. Metadata distinguishes types and update modes confirmed by a
Roblox prefix from likely types inferred from a flag name. It recognizes static
(`F`), dynamic (`D`), and synchronized (`SF`) prefixes; offset names that no
longer include a prefix may still have a likely type inferred from a type suffix
or recognizable name pattern, but that inference is not guaranteed. The offset
feed contains names and addresses, not type metadata, so update mode remains
unknown when the original prefix is missing. Known flag effects are described
where available, separately from Roblox's allowlist category. Use **Refresh**
for the published ClientAppSettings list and **Refresh offsets** to update the
separate memory-offset catalog.

Choose **Add to Fast Flags table** to add the selected flag to the working
configuration. **Inject** applies the selected flag through the memory
injector; **Apply** sends the table configuration. Successful configurations
can be reapplied by Y4hrware while Roblox is running. Flags without a direct
offset may use the injector's runtime lookup fallback, and a lookup can fail
if Roblox does not expose the flag there. String flags are not supported by
memory injection.

The Creator can export Fast Flags as JSON or Y4HR, save them as a preset, or
submit them to Marketplace. **Write Client JSON** is a separate option for
writing supported values to Roblox's `ClientAppSettings.json`; restart Roblox
for file-based settings to take effect. This file-based path is distinct from
memory injection.

### Roblox versions

Open **Roblox Versions** and choose **Refresh** to update the detected
installations and their status. Available actions appear beside each version.
If Roblox has just updated or its status looks incorrect, refresh the list
before trying again.

### Roblox appearance

**Roblox Appearance** lets you preview and apply a font or cursor for Roblox's
interface; it does not change the Windows font or pointer.

To apply a font, select a `.ttf` or `.otf` file in the **Font** card, check the
preview, close all Roblox Player windows, and choose **Apply font**. To apply a
cursor, select a transparent `.png` in the **Cursor** card, check its preview,
close Roblox, and choose **Apply cursor**. Use **Restore** to undo either
customization. After Roblox updates, select the file again and reapply it if
needed.

### Server tools

**Server Tools** provides Blox Fruits server workflows:

- **Join by Job ID** accepts a public server ID or private-server link.
  **Auto Retry** can retry a join when available.
- **Join Player** searches by Roblox username or User ID. Joining depends on
  the player's privacy settings and availability.
- **Server Hop** searches for another available public instance.
- **Recent Job IDs** lists recently launched servers and can be cleared.
- **Server Scout** can add the current server to favorites, a queue, or a
  block list. **Start Queue** controls queue processing.
- **Private Server Manager** saves named private-server links for later use.

These tools do not bypass player privacy settings and depend on the relevant
game and services being available.

## Macros and automation

Open **Macros**, then **My Macros**, to create or edit a personal macro. Give it
a name, choose a trigger, add actions, and save it. The **Macro System**
switch enables or disables macro execution; its hotkey can be changed from
the adjacent key control.

Organize macros with **Add Group** and each macro's group selector. Groups can
be expanded or collapsed, renamed, and removed. Removing a group moves its
macros to **Ungrouped** rather than deleting them. Use the group filter,
favorites, and reorder controls to organize the list. **Overlay** shows or
hides the macro overlay.

**Import TGM** and **Import files** support compatible macro files, including
multiple JSON/Y4HR files and TXT action lists. Confirm or edit imported macro
names and descriptions. Imports retain supported actions, triggers, and
execution settings and go into the selected group, or **Ungrouped**. The
import summary reports files that could not be processed. **Open Folder**
opens the local macro directory.

### Marketplace and shared Tech

Use Marketplace's **Fast Flags** and **Macros** filters to browse different
content types. The search bar can find listings by name, creator, code, or
content type.

Publish a macro with **Publish Macro** from the Macros page: select the local
macro, enter a listing name, and optionally add a password. Use **View** to
inspect a macro before **Install**. Installing adds a local copy and does not
run it; updates from the same listing replace only the copy installed from
that listing.

Fast Flag and macro Marketplace imports support multiple files. Select the
files, provide listing details when prompted, and review the import summary.
Use **View** to inspect content before installation. The **Tech** tab contains
shared macros; publishing and management commands depend on your license role.

## Interface settings and backups

The **Interface**, **Accessibility & density**, and sidebar settings preview
changes and save them to your Y4hrware profile. Options include accent and
surface colors, transparency, blur, corner radius, sidebar size, and tab
order. **Reset** restores default interface values.

On the Macros page, use **Export setup** to save a configuration backup and
**Import setup** to restore one. Review a backup before importing because it
can replace or restore multiple settings. **Recovery**, when available in
Settings, can restore some recently deleted items.

## Replay and clip management

### Record a replay

Replay settings are available under **Replay & Clips**. Choose a replay
duration, frame rate, and resolution, and configure the save hotkey. Start the
replay buffer, then press the displayed hotkey to save the recent footage. A
replay can only be saved while the buffer is active.

### Use Y4hrware Clips

Open **Y4hrware Clips** to browse recordings and manage the library:

- Select a folder in the sidebar to filter clips. Use **+** or **New Folder**
  to create a folder.
- Search by clip name and select a thumbnail to play it.
- Use the star to add or remove a favorite.
- Use a clip's menu for actions such as rename and move.
- Select multiple clips to move them together or send them to trash.
- **Import clips** adds selected video files; **Import folder** imports a
  folder. **Open Folder** opens the library location.

Clip settings control capture options such as cursor inclusion, screen capture
or automatic game detection, and video enhancements. Automatic recording at
application startup can be enabled in Settings; check this option before a
session to avoid an unexpected capture.

## Troubleshooting

- **A tab is missing:** search with `Ctrl+K` and check **Module Manager**.
- **A hotkey does not respond:** confirm the feature is enabled and that the
  key is not assigned to another action. **Center** lists hotkeys and detected
  conflicts.
- **A Roblox appearance change does not apply:** close all Roblox Player
  windows, refresh, select the file again, and retry. Use **Restore** to undo.
- **A macro is missing or does not run:** refresh the list and check its
  enabled state, trigger, and the **Macro System** switch.
- **A tool appears stuck:** review its status. In Settings, **Run health
  check** checks application health; **Export report** saves the report.

Preferences and libraries are managed by the applications. Actions labeled
**Upload**, **Download**, or Marketplace-related use online services. Use
automation only where permitted and in accordance with the relevant platform's
rules. Y4hrware is independent and is not affiliated with or endorsed by
Roblox Corporation.

## Overlay previews

These images illustrate overlays from the Y4hrware interface; they are not
live gameplay.

### Macro overlay

![Preview of the macro overlay](./promo-video/assets/overlays/macro-overlay.png)
