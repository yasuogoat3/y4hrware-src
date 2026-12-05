# Changelog

## 5.0.6

## **Music**

- Add the Windows media-session player to Y4hrware Full, including playback controls, album artwork, seek, and Windows system output volume.
- Add Y4hrware Music as a standalone app. All media control stays local and uses Windows APIs rather than music-service APIs.
- Fix the Music player's elapsed-time display, keep its progress slider moving during playback, and support seeking after the slider receives focus.
- Add a floating, draggable mini-player and allow selecting among available Windows media sessions.
- Keep the synchronized lyric captions in their own overlay so they can be shown alongside the mini-player.
- Forward lyric lookup progress and final results to the captions, and surface native overlay update errors in Music.
- Sync the mini-player with appearance settings, add compact sizing, and update play/pause state immediately.
- Show media artwork in the floating player and polish the music session dropdowns and close control.
- Open a synced lyrics/subtitles view from the Music artwork and load local LRC, SRT, or VTT files.
- Automatically fetch available lyrics from LRCLIB for the active Windows media track and synchronize timed lines with playback.
- Advance lyric highlighting by 500 ms and soften line changes with centered, eased transitions and neighboring-line previews.
- Redesign the lyrics view as an immersive full-screen scene with blurred album artwork, a crisp cover, and large readable lyrics.
- Add an optional lower-screen floating lyric caption overlay that follows synchronized lines over videos.
- Use KG Perfect Penmanship for lyric captions and make the caption overlay click-through while keeping its close button clickable.

## **Overlays and settings**

- Add a setting to include or exclude Y4hrware overlays from supported screen captures and recordings.
- Add an opt-in setting to alternate `RenderTextureTotalBudgetCount` between 350 and 500 during Fast Flag auto-reapply.

## **Macros**

- Verify the macro worker and enabled overlay during startup, retry early worker exits, and report actionable failures.

## **Launcher**

- Fix the launcher window remaining hidden at startup.

## 5.0.3

- Add a temporary offline release that starts without a license and disables database-backed features while preserving local macros, settings, and clips.
- Disable the community leaderboard, Marketplace, online presets, Tech macros, clip sharing, and license heartbeats until online services return.

## 5.0.2

- Add license-authenticated support reports and a focused admin triage inbox.
- Limit automatic diagnostics to invalid JSON responses from the Y4hrware API; keep user reports, local paths and logs out of automatic submissions.
- Replace the admin dashboard with the production-connected Control Room and the official Y4hrware icon.

## 5.0.1

- Prepare the signed automatic updater and release server to accept the planned 1.0.0 relaunch as an authorized rollback.
- Keep rollback support limited to the exact signed version 1.0.0; other downgrades remain blocked.
- Update Y4hrware Clips so it can receive the same planned rollback.

## 5.0.0

- Implemente the Y4hrstrap Roblox launcher into Y4hrware.
- Improve launcher navigation, control alignment and responsive layout.
- Add a styled FPS target picker and refine the fullscreen setting controls.
- Improve the appearance of launcher options, dropdowns and checkboxes.
- Keep Roblox version selection, launch, cleanup, appearance and integration controls in the launcher.

## 4.1.59

- Restore automatic Fast Flag reapplication every 23 seconds.
- Alternate `RenderTextureTotalBudgetCount` between 500 and 350 when that flag is configured.

## 4.1.58

- Reduce the Fast Flag auto-reapply interval from 20 seconds to 5 minutes.

## 4.1.57

- Show whether each Fast Flag in the table has a matching entry in the local offset catalog.

## 4.1.56

- Write Fast Flag boolean values using a one-byte write to avoid overwriting adjacent memory.

## 4.1.55

- Make AHK available to all active license roles instead of restricting access to owner accounts.

## 4.1.54

- Restore direct-offset-only Fast Flag injection and skip runtime-map lookup for faster application.

## 4.1.53

- Reapply saved Roblox font and cursor selections at startup, after Roblox closes if it was already running.
- Make AHK features available to all licensed accounts while keeping shared Tech Macro management owner-only.

## 4.1.52

- Allow customizing the Discord webhook display name and avatar for Blox Fruits presence alerts.

## 4.1.51

- Fix asynchronous secure webhook loading and saving in the Blox Fruits presence monitor, and keep the polling interval dropdown available.

## 4.1.50

- **Clips:** Temporarily disable online clip sharing and usage reporting while keeping local recording and clip management available.
- **Y4hrware:** Allow selecting Discord user IDs to ping in Blox Fruits presence alerts.

## 4.1.49

- **Clips:** Confirm replay saves immediately and continue exporting in the background.
- **Y4hrware:** Allow monitoring Roblox players by username or user ID and include their profile details and a direct server join link in Discord alerts.

## 4.1.48

- **Clips:** Speed up replay export by enabling available hardware Media Foundation transforms and disabling sink-writer throttling.
- **Y4hrware:** Fix JSON argument parsing for Roblox presence checks and Discord webhook requests in the Blox Fruits monitor.

## 4.1.47

- Add a direct Roblox Presence monitor for Blox Fruits with Discord entry alerts.

## 4.1.46

- **Clips:** Give each Clips process its own replay buffer to prevent concurrent versions from overwriting each other's recording.
- **Clips:** Recover abandoned replay buffers without touching a buffer owned by another Clips process.

## 4.1.45

- **Clips:** Prevent concurrent Clips instances from contending for the shared replay buffer.
- **Clips:** Report replay-buffer existence before and after writer finalization when exports fail.

## 4.1.44

- **Clips:** Report the exact Media Foundation stage and finalized buffer size when replay export fails.

## 4.1.43

- **Clips:** Preserve the original replay-export error after restarting the replay recorder.

## 4.1.42

- **Clips:** Keep replay export errors visible in Clips after replay capture restarts.

## 4.1.41

- **Clips:** Add an F9 developer console with UI, injection lookup, write and read-back diagnostics.
- **Clips:** Preserve automatic retry behavior and clarify that a successful memory write does not verify Roblox's visual effect.

## 4.1.40

- Improve runtime lookup for Fast Flags without direct offsets, including broader hash-table fallback and synchronized-prefix variants.
- Expand Fast Flag Creator type clues while keeping inferred types and unknown update modes clearly distinguished.

## 4.1.39

- Improve Fast Flag Creator metadata with prefix-aware types, update modes, and descriptions for known flags.

## 4.1.38

- Make the Fast Flag Creator available to all licensed users; keep AHK tools owner-only.

## 4.1.37

- Add action-based 7-day and 30-day usage leaderboards for Y4hrware and Clips.

## 4.1.36

- Use the Roblox build's FFlagList ToFlag and ToValue offsets for singleton fallback injection.

## 4.1.35

- Route allowlisted Fast Flags through the memory injector and use runtime lookup when no direct offset is available.
- Inject only the selected Fast Flag from the Creator.

## 4.1.34

- Fix Fast Flag Creator layering, theme accent synchronization, toolbar layout, dropdown styling, and official allowlist and dynamic flag matching.

## 4.1.33

- Add an owner-only Fast Flag Creator with JSON/Y4HR export, presets, Marketplace, memory injection and allowlisted ClientAppSettings writing.

## 4.1.32

- Search Marketplace listings by name, creator, code, or content type.
- Publish, preview, and install Marketplace AHK configurations for both World distance and Mouse FOV.

## 4.1.31

- Import one or many Fast Flag files directly into the Marketplace with guided listing details.

## 4.1.30

- Style macro category selectors and add an icon to preset file imports.

## 4.1.29

- Display personal macros in collapsible categories.
- Import one or many macro files directly into the Marketplace with guided listing details.

## 4.1.28

- Organize macros into persistent groups and import multiple macro or Fast Flag files with guided details.
- Publish macros in Marketplace, restore Roblox appearance selections on startup, and persist interface customization reliably.

## 4.1.27

- Remove the experimental Asset Replacements interface and disable its integration with the main app.

## 4.1.26

- Show mode-change tooltips for World distance and Mouse FOV with text-sized widths.

## 4.1.25

- Add Roblox font and arrow cursor previews with reversible customization across installed clients.

## 4.1.24

- Fix local replay clip exports by decoding the buffer before re-encoding the saved clip.

## 4.1.23

- Let all licensed users view and use shared Tech Macros; keep publishing and management owner-only.

## 4.1.22

- Add grouped, multi-ID asset replacement rules with editing and bulk removal.
- Preserve Fleasion group names when importing supported profiles.
- Keep automatic updates enabled by default in fresh builds.

## 4.1.21

- Support empty asset replacement responses and improve the Assets controls.
- Group Asset Replacements in the Roblox navigation category.

## 4.1.18

- Match Fast Flag offsets to the running Roblox build before writing to client memory.
- Serialize injector operations and reject offsets outside the Roblox executable module.

## 4.1.17

- Improved startup reliability by showing the launcher before its update check completes.
- Prevented clip recorder initialization and remote offset downloads from blocking indefinitely.
- Hardened worker shutdown, shared settings access, and offset parsing to reduce crash risks.

## 4.1.16

- Keep Blox Fruits join detection state and its polling timer across settings reloads to prevent repeated server-joined notifications.

## 4.1.15

- Restore Roblox server ping estimates, with measured network latency and cached estimates as fallbacks.

## 4.1.14

- Prefer a median direct network RTT measurement for server ping, using Roblox's server-list estimate only when direct measurement is unavailable.

## 4.1.13

- Show Roblox's server-specific ping estimate when available, with ICMP as a fallback.

## 4.1.12

- Recognize Blox Fruits in-game server hops across sub-places and show location and ping in a compact, lower-right overlay.

## 4.1.11

- Show a top-center, always-on-top overlay over Roblox after joining a Blox Fruits server, with estimated location and ping.

## 4.1.10

- Detect Blox Fruits server hops from Roblox client logs and notify with the joined server's estimated location and network ping.

## 4.1.9

- Added local English OCR detection for Blox Fruits kill messages and automatic replay saving.
- Prevented duplicate auto-clips while a kill message remains visible, including across replay recorder restarts.
- Restored the higher H.264 bitrate for clearer replay recordings.

## 4.1.8

- Reduced replay recording bitrate to produce substantially smaller clips.
- Removed the 2 GB replay buffer cap; recording now only stops to preserve at least 1 GB of free disk space.

## 4.1.7

- Fixed replay clips playing at 2× speed by timestamping captured frames from elapsed recording time and correcting frame pacing after slow captures.
- Fixed case-only clip renames being rejected as duplicate names on Windows, and made rename errors visible while keeping the name editor open.

## 4.1.6

- Made Enter-based clip renaming use a capture-phase keyboard handler, stopped the active preview before saving, and confirmed successful renames in the Clips UI.
- Retry transient Windows sharing locks while renaming a clip.

## 4.1.5

- Fixed clip renaming when a preview or player still held the video open by releasing playback before the rename.
- Kept clip and thumbnail renames consistent, including replacing stale destination thumbnails without leaving the library out of sync.

## 4.1.4

- Fixed renamed clips disappearing from the library until Clips was reopened by updating the in-memory clip list after a successful rename.

## 4.1.3

- Added automatic game detection with Windows Graphics Capture isolated to the active game window; capture stops with an explicit error instead of falling back to the desktop.
- Kept full-screen display recording available as a separate capture mode.

## 4.1.2

- Improved replay frame pacing so static screens retain the configured clip duration.
- Export replays to a temporary file and publish them only after finalization and MP4 integrity checks.
- Preserve failed or interrupted replay buffers in Recovery instead of exposing incomplete files as playable clips.
- Fixed full-screen folder breadcrumb alignment and spacing in Y4hrware Clips.

## 4.1.1

- Added persistent Clips favorites and a dedicated Favorites view.
- Added nested folders, including folder creation, import and clip movement into subfolders.
- Replaced the Clips card options action with a detailed clip view, including preview and management actions.
- Kept favorite and share-link metadata attached to clips when they are renamed or moved.

## 4.1.0

- Opened free public access through the official Y4hrware Discord, with distinct `member`, `crew`, and `owner` roles; Pixel Trigger/AHK remains owner-only.
- Added the `crew` role with a monthly anti-cheat scan requirement and no weekly scan prompt.
- Hardened license role validation, owner-only macro operations, settings persistence and application shutdown behavior.
- Made launcher self-updates verify SHA-256 before atomic replacement and report launch failures.
- Added a restricted release-file fallback for the Vercel API when PostgreSQL is unavailable.
- Added privacy retention cleanup, soft-deleted license records, and clip unsharing that removes the hosted video.
- Added the default Pinterest preview background for users without a saved background, preserving existing custom backgrounds.
- Updated Discord invitations to `discord.gg/syndicatebf` across the app, launcher, public instructions and website code.
- Added public launch, support and privacy documentation.

## 4.0.3

- Improved the macro list's JSON export button visibility and spacing.

## 4.0.2

- Fixed the bottom-right AHK pill so armed, waiting, and cooldown states refresh promptly without repeatedly repositioning the overlay.

## 4.0.1

- Documented and tested the versioned `.y4hr` schema, verified writes before atomic replacement, preserved legacy JSON files during migration, and added JSON import/export with validation and metadata.
- Debounced and serialized settings writes, and added startup, snapshot-cost, process-memory, and thread metrics to performance diagnostics.
- Added independent Mouse FOV opacity and cursor/primary-screen anchoring controls, AHK state explanations, and periodic refresh for the Controls overlay without changing detection behavior.
- Preserved abandoned replay buffers in a Recovery folder after an unexpected exit, identified buffers with a complete MP4 index, reported potentially incomplete files, and added recovery regression tests.
- Added recorder reporting for estimated replay size and available disk space while capture is active, date filters for the Clips library, and lazy-loaded clip thumbnails/video previews to reduce library startup work.
- Refined Clips toolbar hierarchy and responsive selected-item actions so filters, replay controls, and bulk actions remain aligned across window sizes.

## 4.0.0

- Added versioned `.y4hr` storage for personal macros. Valid legacy `.json` macros migrate on use without deleting the original, and unsupported or malformed `.y4hr` files are reported instead of silently executed.
- Routed macro listing, editing, hotkey loading, and AHK macro actions through the `.y4hr` format while retaining legacy JSON compatibility.
- Prevented duplicate enabled macro hotkeys from silently replacing each other and report trigger conflicts with other configured shortcuts.
- Load conflicting legacy macro bindings in a deterministic filename order so the retained trigger is predictable.
- Validate macro commands and key names before saving, with line-specific errors for malformed or unsupported actions.
- Added undo and redo for macro sequence edits, including text changes, insertion, deletion, duplication, and reordering.
- Added multi-select Clips actions to move or send several selected clips to the Recycle Bin, with partial-failure feedback.
- Surface macro deletion failures instead of reporting a successful deletion when a macro file remains.
- Added persistent Mouse FOV indicator color and outline controls plus Smooth, Balanced, and Efficient refresh intervals; defaults retain the existing cyan 2 px / 16 ms behavior.

## 3.4.19

- Fixed Mouse FOV indicator crashes and excessive redraws when changing the radius; radius changes now save once and the overlay only resizes when needed.

## 3.4.18

- Keep the Mouse FOV indicator visible above Y4hrware and other apps; it no longer requires Roblox to be in the foreground.

## 3.4.17

- Added an option to show or hide the Mouse FOV radius indicator around the cursor.

## 3.4.16

- Updated both AHK overlays to show the independent World distance and Mouse FOV modes and cooldowns.

## Conversation retrospective (3.4.6 to 3.4.16)

### Macros and automation

- Added TGMacro `.tgm` import with conversion for supported keyboard, mouse, text, and pause actions; unsupported actions no longer prevent compatible actions from being imported.
- Simplified macro creation with guided actions, a sequence preview, and advanced editing tools kept out of the way.
- Added macro favorites, custom ordering, clearer enabled-state indicators, and persistent preferences.
- Added an AHK send delay and a `SENDKEY` option to send a key immediately or hold it for 1 ms.

### Y4hrware Clips and replay recording

- Redesigned the Clips library and controls, including folder navigation, styled sorting, improved alignment, responsive layout, and three clips per desktop row.
- Improved recorder startup/error reporting and recovery after unexpected failures; moved replay saving off the UI thread and added progress and clearer feedback.
- Added recording safeguards for oversized buffers and low disk space, and remove the temporary session recording on shutdown without deleting saved replays.
- Added a topmost "Replay saved" confirmation that does not capture mouse or keyboard input.
- Fixed Game Bar capture conflicts and limited capture-setting changes to the intended background-recording path.
- Prevented Y4hrware from repeatedly downloading itself when only the Clips app is updated.

### AHK World distance and Mouse FOV

- Added Mouse FOV detection alongside World distance, with independent settings, activation/arm keys, mode cycling, cooldowns, and configurable distance/FOV limits.
- Allowed each category's modes to send a key or run a saved macro, and placed the category settings in separate sub-tabs.
- Updated both the Controls overlay and the small bottom-right AHK overlay to show both categories, their active modes, and cooldowns.

## 3.4.15

- Split AHK World distance and Mouse FOV settings into independent, keyboard-accessible sub-tabs.

## 3.4.5

- Unified the remaining pages, dialogs and controls with the redesigned Y4hrware interface.
- Made the Hotkey Center interactive so supported shortcuts can be changed directly from one place.
- Redesigned Lag Switch, Server Tools, System Tools, Settings and Changelog for clearer daily use.
- Added safer inline validation, reversible actions and recovery history across editable content.
- Improved diagnostics with direct repair actions and fixed layout, scrolling and control alignment issues.
- Fixed the macro editor cut flow so Ctrl+X now behaves like a real cut operation and keeps the copied sequence available for paste.

v3.4.5

## 3.4.2

- Separated Macro status and action columns, redesigned the Macro preview and repaired its confirmation button.
- Fixed pinned sidebar tools returning to the wrong position after unpinning or restarting the app.

v3.4.2

## 3.4.1

- Fixed the Macro page failing to load because the Preview button was initialized outside the application script.

v3.4.1

## 3.4.0

# **Y4HRWARE 3.4.0 WORKFLOW & STABILITY UPDATE**

- Made startup responsive by deferring offset loading and creating the UI editor only when requested.
- Added bounded network waits and protected late background callbacks during shutdown.
- Limited Administrator prompts to the anti-cheat scan and local forensic export, with a clear explanation before Windows UAC.
- Added up to five sidebar favorites, available by right-clicking a tool.
- Added live shortcut conflict prevention across global controls and personal macros.
- Added one-file setup export and import for settings, shortcuts, presets, macros and local UI data.
- Added safe macro previews showing every action, its order and estimated timing without sending keys.
- Unified the stream-proof controls overlay with Macro activity, current AHK mode and cooldown state.

v3.4.0

## 3.3.9

# **Y4HRWARE 3.3.9 RELIABILITY & CREW INTEGRITY UPDATE**

- Added the complete local anti-cheat scan with explicit consent, live progress and non-blocking execution.
- Added weekly checks and a mandatory successful integrity check every 30 days.
- Improved executable, Amcache metadata, residual-folder and renamed-tool detection while keeping full inventories and paths on the device.
- Fixed report upload acknowledgement so completed scans are neither lost nor submitted repeatedly.
- Added ECDSA-signed update manifests, strict download verification and downgrade protection across the app, Clip Manager and launcher.
- Shortened and continuously rotated license sessions, while retaining Windows DPAPI protection for local credentials.
- Hardened release publication and administrative endpoints with strict validation and persistent request limits.
- Improved startup stability, interface consistency, notifications and module status feedback throughout the application.

v3.3.9

## 3.3.0

# **Y4HRWARE 3.3.0 MACRO OVERLAY UPDATE**

- Rebuilt the Macro overlay as a native-hosted HTML/CSS glass interface.
- Added live idle, triggered and running states for every configured macro.
- Added an optional AHK cycle setting that skips the OFF step and loops directly back to Mode 1.
- Redesigned the launcher to match the main app and separated Y4hrware and Y4hrware Clip installation flows.

v3.3.0

## 3.2.9

# **Y4HRWARE 3.2.9 CLIP SETTINGS & UPDATE UI**

- Moved standalone Clip settings to a deterministic LocalAppData path with automatic migration from Roaming.
- Made settings writes atomic and verified them by reading the file back before reporting success.
- Added a dedicated full-screen Clip update view with installation progress and restart status.

v3.2.9

## 3.2.8

# **Y4HRWARE 3.2.8 UPDATE & LICENSE RELIABILITY**

- Restored one-shot automatic updates in the standalone Clip Manager.
- Restricted Clip updates to strictly newer signed releases to prevent restart and same-version update loops.
- Moved the shared license cache to LocalAppData so updates, reboots and executable relocation no longer require reactivation.
- Added automatic migration from every legacy license location used by previous builds.

v3.2.8

## 3.2.7

# **Y4HRWARE 3.2.7 CLIP SETTINGS HOTFIX**

- Fixed the Clip Manager native settings bridge so every recorder and library preference is saved and restored correctly.
- Added backward-compatible reading for settings created by the earlier standalone Clip build.

v3.2.7

## 3.2.6

# **Y4HRWARE 3.2.6 CLIP MANAGER & STREAM-PROOF UPDATE**

- Split Y4hrware Clip into a dedicated native application without injection, AHK, macros, Pixel Trigger or updater code.
- Isolated Clip Manager preferences from the main application settings while keeping the visual theme synchronized.
- Preserved recording, replay hotkeys, imports, library actions and secure clip sharing in the standalone application.
- Matched the main application's frameless, resizable native window and custom title-bar controls.
- Excluded every native overlay from screen and game capture, with a compatibility fallback for older Windows builds.

v3.2.6

## 3.2.5

# **Y4HRWARE 3.2.5 AHK TIMING UPDATE**

- Added a configurable delay between successful AHK detection and key output.
- Set the default humanized send delay to 50 ms without slowing the detection loop.
- Persisted the delay in settings with a safe 0–500 ms range.

v3.2.5

## 3.2.4

# **Y4HRWARE 3.2.4 AHK UPDATE**

- Replaced color-based triggering with the new owner-only AHK proximity system.
- Fixed Roblox process attachment and DataModel child traversal.
- Added the R-input gate for both physical and macro key presses.
- Removed Team Check, connection diagnostics and the generated `ahk_diag.txt` file.
- Reworked the AHK page to match the main Y4hrware interface.

v3.2.4

## 3.2.2

# **Y4HRWARE 3.2.2 PIXEL TRIGGER HOTFIX**

- Fixed the Pixel Trigger overlay cooldown so it updates smoothly every 100 ms.
- Redesigned the Pixel Trigger overlay with a compact glass surface, clearer key state and a dedicated cooldown badge.
- Prevented continuous overlay refreshes from filling the startup log.

v3.2.2

## 3.2.1

# **Y4HRWARE 3.2.1 HOTFIX**

- Removed the experimental Network Lag Switch.
- Kept the improved Roblox detection for the original Lag Switch.
- Restored the stable network behavior from the previous release.

v3.2.1

## 3.1.2

# **Y4HRWARE 3.1.2 HOTFIX**

:RedArrowGS: **Lag Switch detection fixed** - Roblox is now detected independently from Fast Flags Auto Inject.
:RedArrowGS: **More reliable global hotkey** - Roblox is checked again when the Lag Switch key is pressed, including while Y4hrware is minimized.
:RedArrowGS: **General stability improvements**

v3.1.2

## 3.1.1

# **Y4HRWARE 3.1.1 HOTFIX**

:RedArrowGS: **Safer installation path** - Y4hrware now repairs missing local installation folders and falls back to a guaranteed writable Windows location when necessary.
:RedArrowGS: **Fixed black startup window** - improved embedded WebView loading when Windows paths contain spaces, accents or other special characters.
:RedArrowGS: **Improved startup reliability** - the embedded interface is validated before launch and local cache failures now recover cleanly.

v3.1.1

## 3.1.0

# **Y4HRWARE 3.1 ACCOUNT SWITCHER UPDATE**

:RedArrowGS: **New Account Switcher module** - save and organize as many Roblox account profiles as needed.
:RedArrowGS: **Isolated account sessions** - each account opens in its own local Roblox browser profile without exposing session cookies to Y4hrware.
:RedArrowGS: **Quick game access** - assign an optional Place ID and reopen the game page with the selected account session.
:RedArrowGS: **Roblox profile cards** - usernames, display names and avatars are detected automatically.
:RedArrowGS: **Module integration** - Account Switcher can be installed, hidden or restored through the launcher and Module Manager.
:RedArrowGS: **In-app changelog** - browse the complete public release history directly inside Y4hrware.

v3.1.0

## 3.0.1

# **Y4HRWARE 3.0.1 UPDATE**

:RedArrowGS: **Pixel Trigger overlay redesigned**
:RedArrowGS: **Pixel Trigger mode tooltip added**
:RedArrowGS: **Macros and Pixel Trigger now run only while Roblox is focused**
:RedArrowGS: **Replay Buffer upgraded** - choose the recording frame rate and output resolution, including 2K, 4K and native resolution.
:RedArrowGS: **Improved recording quality and performance** - cleaner colors, smarter encoding and more efficient capture settings.
:RedArrowGS: **New in-game clip notification** - saved clips now display a lightweight Y4hrware overlay above the game instead of a Windows notification.
:RedArrowGS: **Fast Flags TXT import** - JSON-formatted `.txt` files can now be imported directly.
:RedArrowGS: **General stability improvements**

v3.0.1

## 3.0.0

# **Y4HRWARE 3.0 MAJOR UPDATE**

## **CHANGES**

:RedArrowGS: **Complete UI customization** - reorganize pages, resize and reorder sections, and build personal workspaces directly from the app.
:RedArrowGS: **New theme system** - choose between seven complete layouts or keep the original interface with your saved settings.
:RedArrowGS: **Custom module tabs** - expose tools such as Fast Flags, Macros, Tech, Pixel Trigger, Marketplace or Server Tools directly in the sidebar.
:RedArrowGS: **Smarter navigation** - grouped tabs automatically adapt to custom layouts and remain controllable from Module Manager.
:RedArrowGS: **New Roblox Repair tools** - clear corrupted cache, remove old crash logs, close stuck processes and run a complete safe repair.
:RedArrowGS: **New Windows Tweaks page** - manage safe gaming settings and reduce unnecessary background capture with reversible controls.
:RedArrowGS: **Pixel Trigger mode feedback** - changing mode now displays the selected key beside the mouse cursor.
:RedArrowGS: **Safer automation** - Pixel Trigger and macros now run only while Roblox is the focused window.
:RedArrowGS: **Local support export** - create a complete local Amcache and USN diagnostic package when advanced troubleshooting is required.
:RedArrowGS: **Improved automatic updates** - updates now replace and restart Y4hrware more reliably without requiring the launcher.
:RedArrowGS: **General interface, navigation and stability improvements**

v3.0.0

Download for crew member → <#1512913479713951805>
Buy for outsider: <#1499219877033021440>

-# Dm me for any issue / bug, same for any idea.

## 2.3.1

# **Y4HRWARE 2.3.1 HOTFIX**

:RedArrowGS: **Fixed automatic in-app updates when a corrected build uses the same release version**
:RedArrowGS: **Improved installed-version synchronization**
:RedArrowGS: **General updater reliability improvements**

v2.3.1

## 2.3.0

# **Y4HRWARE 2.3 UPDATE**

## **CHANGES**

:RedArrowGS: **Automatic in-app updates** - Y4hrware can now download, verify and install updates without opening the launcher.
:RedArrowGS: **New update screen** - follow the download, security verification and automatic restart directly inside the app.
:RedArrowGS: **Maintenance system** - administrators can temporarily disable selected modules, display start and end messages, then restore everything automatically.
:RedArrowGS: **Tech synchronization improved** - existing Owner Macro commands now receive server-side changes while keeping personal hotkey overrides.
:RedArrowGS: **Administration and license improvements** - live controls, sessions and important server actions are faster and more reliable.
:RedArrowGS: **Windows integration improved** - the Y4hrware now have an icon
:RedArrowGS: **General stability and UI fixes**

v2.3.0

Download for crew member → <#1512913479713951805>
Buy for outsider: <#1499219877033021440>

-# Dm me for any issue / bug, same for any idea.

## 2.2.1

# **Y4HRWARE 2.2.1 SECURITY UPDATE**

## **CHANGES**

:RedArrowGS: **Security and license reliability improvements**
:RedArrowGS: **Improved launcher and update safety**
:RedArrowGS: **Live license session management**
:RedArrowGS: **More reliable Roblox offset updates with an automatic fallback**
:RedArrowGS: **General stability improvements**

v2.2.1

Download for crew member → <#1512913479713951805>
Buy for outsider: <#1499219877033021440>

-# Dm me for any issue / bug, same for any idea.

## 2.2.0

# **Y4HRWARE 2.2 UPDATE**

## **CHANGES**

═════════════════════════════

:RedArrowGS: **Custom installation added**
:RedArrowGS: **Launcher upgraded**
:RedArrowGS: **Server Scout added**
:RedArrowGS: **Marketplace V2 added**
:RedArrowGS: **Performance & Hotkey Center added**
:RedArrowGS: **Backup & Sync added**
:RedArrowGS: **General UI and performance improvements**

## **DETAILS**

═════════════════════════════

:RedArrowGS: **Custom installation** - choose which Y4hrware features you want before installing. Disabled modules can still be enabled later from Module Manager.
:RedArrowGS: **Improved launcher** - the launcher now remembers your license key, updates itself automatically and makes every installation option easier to access.
:RedArrowGS: **Server Scout** - favorite servers, blacklist unwanted Job IDs, view better server information and create an Auto Join queue.
:RedArrowGS: **Marketplace V2** - rate and favorite community presets, discover verified creators and receive updates for installed configurations.
:RedArrowGS: **New Center tab** - view Y4hrware's live CPU and memory usage with circular gauges, receive performance recommendations and find conflicting hotkeys.
:RedArrowGS: **Backup & Sync** - export or restore your settings, presets, macros, private servers and other important Y4hrware data from your Profile.
:RedArrowGS: **Replay notifications** - saved clips now trigger a Windows notification that remains visible while playing.
:RedArrowGS: **UI and performance** - Module Manager, launcher scrolling and several background systems were improved for a smoother experience.

v2.2.0
Download for crew member → <#1512913479713951805>
Buy for outsider: <#1499219877033021440>

-# Dm me for any issue / bug, same for any idea.

## 2.1.0

# **Y4HRWARE 2.1 UPDATE**

## **CHANGES**

═════════════════════════════

:RedArrowGS: **Public clip sharing added**
:RedArrowGS: **Y4hrware clip pages and Discord embeds added**
:RedArrowGS: **Replay Buffer cursor capture improved**
:RedArrowGS: **Replay thumbnails improved**
:RedArrowGS: **Pixel Trigger calculator added**
:RedArrowGS: **Pixel Trigger cooldown behavior fixed**
:RedArrowGS: **Pixel Trigger layout and scrolling fixed**
:RedArrowGS: **General performance and background usage improved**

## **DETAILS**

═════════════════════════════

:RedArrowGS: **Create a clip link** - clips from Clip Manager can now be uploaded securely and shared through a public Y4hrware link.
:RedArrowGS: **Custom viewing page** - every shared clip opens on a dedicated Y4hrware video page instead of exposing the raw hosting URL.
:RedArrowGS: **Discord embeds** - shared links include video metadata for cleaner previews when posted on Discord and compatible platforms.
:RedArrowGS: **Persistent share actions** - after a clip has been shared, its Share button becomes Copy Link so the existing link can be reused instantly.
:RedArrowGS: **Share controls** - Copy Link and Open Link now use dedicated styled actions consistent with the rest of the application.
:RedArrowGS: **Secure clip registration** - uploaded clips are verified by the server, linked to the owner's license and stored with a unique public share ID.

:RedArrowGS: **Cursor capture** - Replay Buffer clips now always include the mouse position, including when Roblox hides its own cursor.
:RedArrowGS: **Replay thumbnails** - a thumbnail is generated immediately after a replay is saved, improving its appearance inside Clip Manager.
:RedArrowGS: **Thumbnail loading** - missing thumbnail generation is rate-limited to avoid unnecessary repeated video work while browsing clips.

:RedArrowGS: **Pixel Position Calculator** - Pixel Trigger can detect the primary display resolution and automatically apply Normal or Human Blox Fruits coordinates.

:RedArrowGS: **Lower idle usage** - inactive Pixel Trigger, Replay Buffer status and hidden WebView tasks now poll less frequently.
:RedArrowGS: **Faster pixel scanning** - the Pixel Trigger reuses its desktop capture context and no longer writes continuous per-pixel diagnostic logs.
:RedArrowGS: **Background UI optimization** - passive interface updates are skipped while Y4hrware is minimized or hidden in the system tray.
:RedArrowGS: **Log protection** - oversized diagnostic logs are automatically cleared to prevent unlimited file growth.

v2.1.0

Download → <#1512913479713951805>

## 2.0.0

# **Y4HRWARE 2.0 UPDATE**

## **CHANGES**

══════════════════════════════

:RedArrowGS: **Native Replay Buffer added**
:RedArrowGS: **Roblox Server Tools added**
:RedArrowGS: **Private Server Manager added**
:RedArrowGS: **Advanced Roblox version detection added**
:RedArrowGS: **Module Manager added**
:RedArrowGS: **Main navigation reorganized**
:RedArrowGS: **Marketplace and Pixel Trigger integration expanded**
:RedArrowGS: **Clip Manager upgraded**
:RedArrowGS: **Major UI/UX consistency update**
:RedArrowGS: **Performance, stability and error handling improved**

## **DETAILS**

══════════════════════════════

:RedArrowGS: **Native Replay Buffer** - capture the previous 15 or 30 seconds with a configurable global hotkey, even while Y4hrware is minimized to the system tray.
:RedArrowGS: **GPU recording pipeline** - Screen 1 is captured through D3D11 Desktop Duplication, converted to NV12 on the GPU and sent to the Windows hardware H.264 encoder without OBS or external recording software.
:RedArrowGS: **Recording controls** - choose between 30/60 FPS and multiple quality levels, turn the Replay Buffer ON or OFF to control resource usage, and keep duration, quality, FPS and hotkey settings between launches.
:RedArrowGS: **Clip integration** - saved replays are automatically placed in the `Replays` session inside Clip Manager, while the active temporary buffer remains hidden.

:RedArrowGS: **Join by Job ID** - launch Blox Fruits directly into a specific public server, with an optional Auto Retry mode for full servers.
:RedArrowGS: **Join Player** - resolve a Roblox username or User ID through Roblox presence and join the player's current public instance directly when their privacy settings allow it.
:RedArrowGS: **Server Hop** - automatically find an available public Blox Fruits server and launch it without opening the browser.
:RedArrowGS: **Server history** - recently used Job IDs are saved locally for quick reuse.
:RedArrowGS: **Private Server Manager** - save private-server links with custom names, launch, copy, edit or delete them, and view their last launch date.

:RedArrowGS: **Roblox Version** - detect the current live Roblox version, every locally installed version and the version currently running.
:RedArrowGS: **Compatibility guidance** - clearly warn when the stable version is missing, installed but not running, or replaced by an incompatible beta/older client.
:RedArrowGS: **Version launcher** - launch any detected Roblox installation directly and refresh detection without restarting Y4hrware.

:RedArrowGS: **Module Manager** - enable or hide major Y4hrware features and restore every module with one action.
:RedArrowGS: **Grouped navigation** - Fast Flags, Roblox Versions, Lag Switch and Server Tools now share the unified `Roblox Tools` workspace.
:RedArrowGS: **Automation workspace** - Macros, Tech and Pixel Trigger are grouped into consistent subtabs.
:RedArrowGS: **Library workspace** - Presets and Marketplace are grouped together while Clip Manager remains an independent feature.

:RedArrowGS: **Marketplace** - Fast Flags and Pixel Trigger configurations can be filtered, previewed, published and installed from dedicated cards.
:RedArrowGS: **Pixel Trigger** - complete trigger settings can be shared through Marketplace and restored when installed.
:RedArrowGS: **Tech synchronization** - missing server commands are downloaded, new commands are merged without deleting existing data, and trigger changes update only the matching owner override.

:RedArrowGS: **UI/UX overhaul** - shared headers, toggles, search bars, buttons, cards, spacing and responsive behavior now follow the same visual system across the application.
:RedArrowGS: **Sidebar improvements** - tab ordering can be changed directly from the sidebar, with configurable position and expanded size.
:RedArrowGS: **Fast Flags fixes** - toolbar sizing now adapts correctly when the sidebar is expanded and actions remain inside the interface.
:RedArrowGS: **Marketplace fixes** - vertical cards, action spacing and scrolling were corrected to prevent cropped buttons.

:RedArrowGS: **Startup improvements** - Y4hrware can start silently in the tray while macros, Pixel Trigger, overlays and global hotkeys remain active.
:RedArrowGS: **Error handling** - clearer feedback was added for Roblox presence restrictions, unavailable servers, corrupted Roblox versions and incompatible recording hardware.

v2.0.0

Download → <#1512913479713951805>

## 1.4.0/1.5.0

# **Y4HRWARE UPDATE**

## **CHANGES**

══════════════════════════════

:RedArrowGS: **Clip Manager added**
:RedArrowGS: **Advanced UI customization added**
:RedArrowGS: **Sidebar customization and tab reordering added**
:RedArrowGS: **Tech macro synchronization improved**
:RedArrowGS: **Single-file application packaging added**
:RedArrowGS: **Launcher and update system upgraded**
:RedArrowGS: **Windows Auto Start and system tray support added**
:RedArrowGS: **Pixel Trigger Marketplace support added**
:RedArrowGS: **General UI/UX, stability and performance improvements**

## **DETAILS**

══════════════════════════════

:RedArrowGS: **Clip Manager** - import, organize, rename, move, preview and manage gameplay clips from dedicated session folders.
:RedArrowGS: **Custom UI** - customize interface colors, accent colors, backgrounds and navigation behavior from the Settings tab.
:RedArrowGS: **Sidebar** - place the sidebar on the left, right, top or bottom, adjust its expanded size and reorder tabs directly with drag and drop.
:RedArrowGS: **Tech system** - tech are downloaded from the server when missing, while new commands are merged without deleting existing commands or user overrides.
:RedArrowGS: **Macro overrides** - changing a trigger key now updates only the corresponding owner macro override.
:RedArrowGS: **Single EXE** - the application UI and scripts are now embedded directly inside `y4hrware.exe`; clients no longer need separate HTML or JavaScript files.
:RedArrowGS: **Launcher updates** - the launcher now downloads and installs only `y4hrware.exe` from the update server.
:RedArrowGS: **Windows startup** - Auto Start now launches Y4hrware silently in the system tray while macros, hotkeys, overlays and Pixel Trigger remain active.
:RedArrowGS: **System tray** - minimizing hides the window to the tray; left-click restores it and the tray menu can open or fully exit the application.
:RedArrowGS: **Marketplace categories** - publish, preview, filter and install both Fast Flags presets and complete Pixel Trigger configurations.

v1.4.0

Download → <#1512913479713951805>
New launcher -> https://discord.com/channels/1128254849939677185/1512913479713951805/1530209021309747253

## 1.3.0

# **Y4HRWARE UPDATE**

## **CHANGES**

══════════════════════════════

:RedArrowGS: **Macro system upgraded**
:RedArrowGS: **Tech system patched**
:RedArrowGS: **Pixel Trigger / AHK added**
:RedArrowGS: **Pixel Trigger / AHK overlay added**
:RedArrowGS: **Server updates**
:RedArrowGS: **General stability and polish improvements**

## **DETAILS**

══════════════════════════════

:RedArrowGS: **Macro system** - core macro flow improved and stabilized.
:RedArrowGS: **Tech system** - old trigger key bug patched.
:RedArrowGS: **Pixel Trigger / AHK** - new pixel trigger and AHK system with overlay.

v1.3.0

Download → <#1512913479713951805>

## 1.2.0

# **Y4HRWARE UPDATE**

## **CHANGES**

══════════════════════════════

:RedArrowGS: **Macro system added**
:RedArrowGS: **Tech system added**
:RedArrowGS: **Macro/Tech overlay added**
:RedArrowGS: **GIF/video background support added**
:RedArrowGS: **Server updates**
:RedArrowGS: **General stability and polish improvements**

## **DETAILS**

══════════════════════════════

:RedArrowGS: **Macro system** - core macro flow improved and stabilized.
:RedArrowGS: **Tech system** - premade Blox Fruits tech macros added.
:RedArrowGS: **Background** - backgrounds now fully support GIF and video files.

v1.2.0

Download → <#1512913479713951805>

## 1.0.0

- **Y4hrware Music:** Release Y4hrware Music as a standalone Windows media-session player.
