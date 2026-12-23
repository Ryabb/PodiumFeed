<p align="center">
  <img src="docs/images/banner.jpg" alt="SimpleSpeaker Feed" width="100%">
</p>

<p align="center">
  <img alt="Platform" src="https://img.shields.io/badge/platform-Windows%20x64-0078D4?style=flat-square&logo=windows">
  <img alt="Zoom Meeting SDK" src="https://img.shields.io/badge/Zoom%20Meeting%20SDK-7.2.6-2D8CFF?style=flat-square&logo=zoom&logoColor=white">
  <img alt="NDI" src="https://img.shields.io/badge/NDI-6.3%2B-6A1B9A?style=flat-square">
  <img alt="OBS" src="https://img.shields.io/badge/OBS-DistroAV-302E31?style=flat-square&logo=obsstudio&logoColor=white">
  <img alt="Language" src="https://img.shields.io/badge/C%2B%2B-17-00599C?style=flat-square&logo=cplusplus">
  <a href="https://github.com/Ryabb/SimpleSpeakerFeed/actions/workflows/build.yml"><img alt="Build" src="https://img.shields.io/github/actions/workflow/status/Ryabb/SimpleSpeakerFeed/build.yml?branch=main&style=flat-square&label=build"></a>
  <a href="LICENSE"><img alt="License: MIT" src="https://img.shields.io/badge/license-MIT-3DA639?style=flat-square"></a>
</p>

<p align="center">
  <a href="#features">Features</a> •
  <a href="#screenshots">Screenshots</a> •
  <a href="#installation">Installation</a> •
  <a href="#usage">Usage</a> •
  <a href="#configuration">Configuration</a> •
  <a href="#troubleshooting">Troubleshooting</a> •
  <a href="#license">License</a>
</p>

---

**SimpleSpeaker Feed** is a small Windows app for Zoom. It joins a meeting as a participant called
**SimpleSpeaker Feed**, follows whoever is talking, and sends their video and the mixed meeting audio to OBS
as a single NDI source, **ZOOM ACTIVE SPEAKER**. No Zoom Rooms licence or capture card needed.

```mermaid
flowchart LR
    Z["Zoom meeting"] -->|Meeting SDK| B["SimpleSpeaker Feed<br/>(joins the meeting)"]
    B -->|"NDI: ZOOM ACTIVE SPEAKER"| O["OBS + DistroAV"]
    B -.->|"NDI: ZOOM CHAT (optional)"| O
```

## Features

- **Active speaker switching**: cuts to the loudest person, with a switch delay and minimum hold time so the picture doesn't flicker.
- **Video and audio in one source**: the speaker's video plus the mixed meeting audio, at 360p, 720p or 1080p.
- **Camera-off speakers**: shows their Zoom profile picture and name (or initials), or skips them.
- **Idle picture**: when nobody talks, hold the last speaker or show an image, transparency or black.
- **Chat pop-ups**: Zoom chat messages pop up and fade out, as their own see-through NDI source or drawn onto the speaker video.
- **Windows 11 style app**: double-click the exe for a settings window with sidebar pages, a live view of who is on air, auto-save and light/dark themes.
- **Tray icon**: shows the status at a glance; click it for a pop-up with the current speaker, and errors pop up by the tray.
- **Test pattern**: colour bars, tone and sample chat to check the NDI → OBS path without a meeting.
- **Scriptable**: runs from the command line too, and leaves the meeting when a `STOP` file appears.

## Screenshots

<p align="center">
  <img src="docs/images/ui-meeting-light.png" alt="Meeting page while live" width="720"><br>
  <sub>The Meeting page while live: who is on air, the meeting, time on air and recent activity.</sub>
</p>

<table>
  <tr>
    <td width="50%"><img src="docs/images/ui-meeting-dark.png" alt="Meeting page, dark theme"></td>
    <td width="50%"><img src="docs/images/ui-output-light.png" alt="Video output page"></td>
  </tr>
  <tr>
    <td align="center"><sub>Dark theme (<code>THEME=dark</code>, or follow Windows)</sub></td>
    <td align="center"><sub>Video output settings</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/ui-chat-dark.png" alt="Chat pop-ups page"></td>
    <td width="50%"><img src="docs/images/ui-idle-light.png" alt="When nobody talks page"></td>
  </tr>
  <tr>
    <td align="center"><sub>Chat pop-up settings</sub></td>
    <td align="center"><sub>What to show when nobody talks</sub></td>
  </tr>
</table>

<p align="center">
  <img src="docs/images/ui-tray-dark.png" alt="Tray pop-up" width="340"><br>
  <sub>Tray pop-up: click the tray icon to see who is on air.</sub>
</p>

**Output**

<table>
  <tr>
    <td width="50%"><img src="docs/images/output-speaker-chat.png" alt="Camera-off speaker card with chat pop-ups"></td>
    <td width="50%"><img src="docs/images/output-test-pattern.png" alt="Test pattern with sample chat"></td>
  </tr>
  <tr>
    <td align="center"><sub>Camera-off speaker with chat pop-ups (<code>CHAT=overlay</code>)</sub></td>
    <td align="center"><sub>Test pattern with sample chat (<code>--test-pattern</code>)</sub></td>
  </tr>
</table>

## Requirements

| Component | Requirement |
|---|---|
| **OS** | Windows 10 / 11 or Windows Server, x64 |
| **Zoom** | A Zoom Marketplace *General App* with **Meeting SDK** turned on. Meetings must be hosted on the same Zoom account as the app. |
| **NDI** | [NDI Runtime 6.3+](https://github.com/DistroAV/DistroAV/wiki/1.-Installation#required---ndi-runtime) |
| **OBS** | OBS Studio with the [DistroAV](https://github.com/DistroAV/DistroAV) plugin |
| **Build tools** | Only to build it yourself: Git, CMake, Visual Studio 2022 Build Tools (C++), Zoom Meeting SDK for Windows 7.2.6 |

## Installation

### 1. Create the Zoom app

1. Go to <https://marketplace.zoom.us> → **Develop → Build App → General App**.
2. Under **Features → Embed**, turn on **Meeting SDK**.
3. Copy the **Client ID** and **Client Secret** (Development credentials are fine for your own meetings).
   Each install uses its own Zoom app: the download doesn't include any credentials.

Then turn on recording permissions (the app receives video through Zoom's local-recording permission).
In zoom.us → **Settings → Recording**, turn on **Local recording** and
**Hosts can give participants the permission to record locally**.

### 2. Install OBS and NDI

```powershell
winget install -e --id OBSProject.OBSStudio
winget install -e --id DistroAV.DistroAV
```

Then install the **NDI Runtime 6.3+** ([download](https://github.com/DistroAV/DistroAV/wiki/1.-Installation#required---ndi-runtime)). DistroAV needs it too.

### 3. Get the app

**Download (easiest):** get `SimpleSpeakerFeed-<version>-win-x64.zip` from
[Releases](https://github.com/Ryabb/SimpleSpeakerFeed/releases/latest) and unzip it, e.g. to `C:\SimpleSpeakerFeed`.
The exe isn't code-signed yet, so SmartScreen may warn the first time: **More info → Run anyway**.

**Or build it yourself:** download the **Meeting SDK for Windows** from your Zoom app's Embed page and
unzip it so `C:\sdk\zoom-sdk\x64\h\zoom_sdk.h` exists, then:

```powershell
winget install -e --id Git.Git
winget install -e --id Kitware.CMake
winget install -e --id Microsoft.VisualStudio.2022.BuildTools --override "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
git clone https://github.com/Ryabb/SimpleSpeakerFeed.git
cd SimpleSpeakerFeed
.\scripts\build.ps1                       # or: .\scripts\build.ps1 -ZoomSdk D:\path\to\x64
```

The script builds the app to `build\Release\` and runs the unit tests.

### 4. Configure

In the app folder (the unzipped release, or `build\Release`):

```powershell
copy .env.example .env
notepad .env                              # paste the Client ID and Client Secret
```

Keep `.env` next to `SimpleSpeakerFeed.exe`. It holds your Zoom credentials, so never commit it.

## Usage

### Settings window

Double-click **`SimpleSpeakerFeed.exe`**.

1. Enter the **meeting ID** and **passcode**, and change any settings in the sidebar pages. Changes
   save to `.env` by themselves, so they're filled in next time. (The Client ID and Secret stay in
   `.env` only.)
2. Press **Send test pattern** to check NDI → OBS first (colour bars, tone and sample chat).
3. Press **Join meeting**. The Meeting page shows the status and who is on the feed;
   **Leave meeting** leaves. Settings are locked while the bot is in a meeting.

The tray icon shows the status too: click it for a pop-up with the current speaker, or right-click
for **Open**, **Stop** and **Exit**. If something goes wrong, the pop-up appears by itself.

When Zoom asks, the host must **allow recording** for *SimpleSpeaker Feed* (or make it a co-host).

### Command line

```powershell
cd C:\SimpleSpeakerFeed                   # the app folder
.\SimpleSpeakerFeed.exe --test-pattern       # colour bars + tone
.\SimpleSpeakerFeed.exe 12345678901 passcode # join a meeting; Ctrl+C to leave
.\SimpleSpeakerFeed.exe --sign-in            # Sign in with Zoom (when there's no Client ID/Secret)
.\SimpleSpeakerFeed.exe --sign-out
.\SimpleSpeakerFeed.exe --help
```

To make a running instance leave the meeting from a script, create an empty file named `STOP` next to the exe.

### Add the feed to OBS

**Sources → + → NDI™ Source** → pick **ZOOM ACTIVE SPEAKER**.

### Chat pop-ups (optional)

Set `CHAT` in `.env` (or on the **Chat pop-ups** page). Messages pop up in the bottom-left corner and fade
out after a few seconds.

- `CHAT=source`: the pop-ups are their own see-through NDI source, **ZOOM CHAT**. Add it above the
  speaker (or in any scene) and move or resize it there.
- `CHAT=overlay`: the pop-ups are drawn onto the ZOOM ACTIVE SPEAKER picture.

`--test-pattern` sends sample messages when `CHAT` is set, so you can check the look without a meeting.

## Configuration

All settings live in `.env` next to the exe. See [`.env.example`](.env.example) for a commented copy.

| Setting | Default | Description |
|---|---|---|
| `ZOOM_SDK_CLIENT_ID`, `ZOOM_SDK_CLIENT_SECRET` | | Credentials from your Zoom Marketplace app. Leave empty to use **Sign in with Zoom** instead (builds with a sign-in service) |
| `SIGN_IN_SERVICE` | built in | Another sign-in service (`https://...`, see [`service/`](service/)), or `off` |
| `MEETING_ID`, `MEETING_PASSCODE` | | Meeting the settings window joins (saved by the window) |
| `BOT_NAME` | `SimpleSpeaker Feed` | Name in the participant list |
| `NDI_NAME` | `ZOOM ACTIVE SPEAKER` | Source name in OBS |
| `RESOLUTION` | `720` | `360`, `720` or `1080` (1080 depends on your Zoom plan) |
| `SWITCH_DELAY_MS` | `600` | How long someone must be loudest before the feed cuts to them |
| `MIN_HOLD_MS` | `2000` | Shortest time on one speaker |
| `SILENCE_DB` | `-45` | Quieter than this (dBFS) doesn't count as talking |
| `NO_CAMERA` | `picture` | Camera-off speaker: `picture` shows their profile picture and name (initials if none), `skip` ignores them. Old `VIDEO_ONLY=true` still means `skip` |
| `SEND_AUDIO` | `true` | Include the meeting audio |
| `IDLE` | `hold` | When nobody talks: `hold` the last speaker, `image`, `transparent` or `black` |
| `IDLE_IMAGE` | `idle.png` | Picture for `IDLE=image` (next to the exe, or a full path) |
| `IDLE_AFTER_MS` | `5000` | Silence this long before switching to the idle picture |
| `CHAT` | `off` | Chat pop-ups: `off`, `source` (own NDI source) or `overlay` (on the speaker video) |
| `CHAT_NDI_NAME` | `ZOOM CHAT` | Source name for `CHAT=source` |
| `CHAT_SHOW_SECONDS` | `12` | How long each message stays up |
| `CHAT_MAX` | `3` | Messages on screen at once (the oldest goes early) |
| `CHAT_ZOOM` | `100` | Pop-up size in percent: `150` = half again as big, `200` = twice (50–300) |
| `CHAT_PRIVATE` | `true` | Also show messages sent privately to the bot |
| `THEME` | `system` | Settings window colours: `system` (follow Windows), `light` or `dark` |
| `ZOOM_ZAK` | | Only if meetings require signed-in users |
| `ZOOM_OBF_TOKEN` | | Only for meetings hosted on another Zoom account |

Logs are written to `logs\SimpleSpeakerFeed.log` in the app folder.

## Troubleshooting

| Problem | Fix |
|---|---|
| `NDI runtime not found` | Install the NDI Runtime 6.3+ (see [Requirements](#requirements)) |
| `Zoom sign-in failed: Client ID or secret is wrong` | Copy them into `.env` again |
| `Waiting for recording permission` | The host clicks **Allow**, or makes the bot a co-host. Check the recording settings in [step 1](#1-create-the-zoom-app) |
| `Host denied recording permission. Not asking again` | The app asks only once. The host can still allow it: **Participants → More → Allow Record** next to the bot, or make it a co-host |
| `meeting is hosted on a different Zoom account` | The meeting must be hosted on the Zoom account that owns the app |
| Picture never switches | Lower `SILENCE_DB` (e.g. `-50`) and make sure people are unmuted |
| Camera-off speakers show initials, not their photo | They have no Zoom profile picture, joined as a guest, or the host turned on *Hide profile pictures* |
| Profile picture looks a bit soft | Normal: Zoom only gives the app a small (about 96×96) copy of the picture |
| No chat pop-ups | Check `CHAT` in `.env`. The log says `Showing Zoom chat messages`, then `Chat from ...` for each message. `Chat is turned off in this meeting` means the host disabled chat |
| Emoji in chat show as outlines | Normal: the pop-ups draw emoji in one colour |
| Build error in a Zoom header | The app is built against Meeting SDK 7.2.6. Use that version, or note which version you downloaded when reporting it |

## License

MIT. See [LICENSE](LICENSE).

The NDI headers in `third_party/ndi` are covered by the MIT notice in each file and the
[NDI SDK License Agreement](third_party/ndi/NDI%20SDK%20License%20Agreement.pdf). The Zoom Meeting SDK
is not in this repository; download it from Zoom under Zoom's terms. Release zips include the SDK's
runtime files (and its open-source notices) as part of the app, plus the Microsoft Visual C++ runtime.

<sub>NDI® is a registered trademark of Vizrt NDI AB. Zoom is a trademark of Zoom Communications, Inc.
SimpleSpeaker Feed is not affiliated with or endorsed by either.</sub>
