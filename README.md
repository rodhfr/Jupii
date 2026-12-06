# Jupii

Linux desktop and Sailfish OS app for playing multimedia on UPnP/DLNA devices

<a href='https://flathub.org/apps/net.mkiol.Jupii'><img width='240' alt='Download on Flathub' src='https://dl.flathub.org/assets/badges/flathub-badge-en.png'/></a>

## Contents of this README

- [Description](#description)
- [How to install](#how-to-install)
- [Building from sources](#building-from-sources)
- [Contributing to Jupii](#contributing-to-jupii)
- [How to support](#how-to-support)
- [License](#license)

## Description

**Jupii** let you play audio, video and image files on any device on your local network that supports UPnP/DLNA, such as smart speaker, smart TVs, gaming consoles, and more.

In addition to the typical features you might expect from this type of application, **Jupii** also has some unique functionalities such as:

- support many different internet services as media source (Bandcamp, SoundCloud, YouTube and many more)
- live casting of video/audio from camera or microphone
- screen mirroring (only on X11)
- recorder that let you to extract music from internet radio streams

This app can be used in two different UPnP/DLNA modes:

- **Playback Control mode**: Using Jupii, you connect to the player device (e.g. smart speaker) and transfer media from your phone/computer to this device.
- **Media Server mode**: Using your playback device (e.g. smart TV), you browse and play media files shared by Jupii.

On Linux desktop, choose **Settings → Watch video folder → Choose folder** to
automatically add videos from a folder (including subfolders) to the play queue.
The choice is saved across restarts. Jupii checks every five seconds while open
and waits for a file's size and modification time to remain unchanged between
checks before importing it. Files already queued are skipped. Removing an item
from the queue does not import it again during that session; restarting Jupii
rescans the folder. Disabling monitoring leaves queued items in place, and deleting
a file does not remove its queue entry. If UPnP queue sharing is enabled, imported
items are accessible to devices on the local network.

## How to install

### Browser remote control (Linux desktop)

Enable **Settings → Browser remote control** and open the displayed link on a
phone on the same network. Keep Jupii running. The responsive page supports device
selection/discovery, the play queue, play/pause, previous/next, stop, seeking,
volume and mute. Available controls depend on the selected UPnP device.
The player shows video and audio codecs for local files; use the information
button on a queue item to inspect it without playing it. For supported LG
renderers, Jupii prepares incompatible audio and subtitles during playback.

The HTTP control server listens on TCP port **9093**. Allow that port on your
computer's firewall for your local network if needed. The link contains an access
key; API requests require it. **Reset remote access key** invalidates old links.
HTTP is intended for a trusted local network; do not expose this port to the
internet. Monitoring and playback continue to use the existing Jupii queue.

### HTTP API for MoeSeason

Enable Browser remote control and set the watched video folder in Jupii. Use
the host and port from the remote-control link as the base URL. Send the part
after `#` in `Authorization: Bearer <key>` on every API request. A backend on
the same LAN can call Jupii directly. Keep the key on the backend. Requests
with a browser `Origin` must match the Jupii host and port.

1. Open the prepared episode file from the MoeSeason library as a stream.
   Send its bytes as the raw body of `POST /api/upload?value=<filename>` with
   `Content-Length` set to the file size. Use the original basename, including
   its extension, as `value`. Percent-encode each query value in UTF-8 using
   `%20` for spaces. The API accepts recognized video extensions and files up
   to 20 GiB. On success, HTTP 201 returns `{"ok":true,"filename":"…"}`.
2. Poll `GET /api/state` until `queue` contains a row whose `filename` matches
   the upload response. The scanner adds the row asynchronously. Use its
   opaque `id` for commands. Watched videos use their filename as the display
   title unless an explicit playlist title was supplied. If
   `canRescanVideoFolder` is true, the rescan command can trigger another scan.
3. Read `devices` from the same state. If needed, call `POST /api/discover`
   and poll until discovery finishes. Select a device with
   `POST /api/device?value=<devices[].id>` and wait for `connected` and the
   matching `deviceId`.
4. Call `POST /api/play?value=<queue[].id>` and follow `playbackRequest` for the
   selected item. `status` reports `requested`, `preparing`, `starting`,
   `playing` or `failed`. While playing, use `queue[].active`, `playing`,
   `position` and `duration` to update the client. Jupii advances through its
   queue according to the configured play mode and renderer support.

MoeSeason also calls `POST /api/moeseason-ensure-retention` before uploading a
batch. It sends a `limit` count and a JSON-encoded `files` query value with the
generated filename for each episode. Jupii removes the oldest `moeseason-*`
videos from the watched folder until at most three remain, while preserving
the active item. This endpoint never removes unrelated videos and permanently
deletes eligible files.

A client can stream an episode using curl. The shell variable
`JUPII_AUTHORIZATION` holds the complete Authorization header.

```sh
curl --fail-with-body --request POST -H "$JUPII_AUTHORIZATION" \
  -H 'Content-Type: application/octet-stream' --upload-file "$episode_file" \
  "$jupii_url/api/upload?value=$encoded_filename"
```

MoeSeason's prepared MP4 is H.264 with stereo AAC and may already contain
burned-in subtitles. Selectable tracks are available through `subtitles.tracks`
when Jupii can switch tracks for the current source and renderer.

All commands below use POST under `/api/`. Send parameters in the query.
Commands generally return HTTP 200 when accepted or 202 for asynchronous
work. Confirm the outcome in `GET /api/state`.

| Command | Parameters and behavior |
| --- | --- |
| `discover`, `device`, `reconnect` | Discover devices, select one by `value=<device ID>`, or reconnect by ID. Reconnect defaults to `lastDeviceId`. |
| `play`, `pause`, `stop` | Pass an item ID to play it, or omit it to play or resume the selection. |
| `previous`, `next` | Follow `prevSupported` and `nextSupported`. |
| `seek` | Absolute position in seconds as `value`. For a skip button, add or subtract the offset from `position` and clamp to zero and `duration`. Check `seekSupported`. |
| `volume`, `mute` | Send `value=0` to `100` for volume or `value=true` or `value=false` for mute. Check `volumeSupported`. |
| `media`, `subtitle` | Inspect an item by ID. To switch tracks, send `value=<subtitles.id>&track=<index>`. Use `-1` for automatic or `-2` to disable subtitles. |
| `upload`, `youtube` | Upload a file as above, or send an encoded YouTube video URL as `value`. Follow `youtubeQueue` and `youtubeLastFailure` for downloads. |
| `rescan-video-folder`, `sort` | Reread the watched folder or sort the queue by title. |
| `move-up`, `move-down`, `move-top`, `move-bottom` | Move the item identified by `value`. |
| `remove`, `trash` | Remove the item identified by `value`. Trash also moves the file to the system trash when `queue[].trashable` is true. |
| `restart` | Interrupts playback. After receiving 202, poll until `instanceId` differs from the one in the response. |
| `convert-aac` | Compatibility endpoint. Inspect a local file with `media` first, then pass its item ID to create an AAC copy. |

Error responses include 401 for invalid or absent credentials, 403 for an
untrusted browser origin, 400 for invalid input, 404 for a missing item,
405 for an invalid method and 409 for a conflict such as a duplicate upload
filename or a busy queue. Use a different basename to upload a distinct file
when a filename is already in use. Uploads without a valid length or over
20 GiB return 413. Insufficient space or write failures can return 507.

- Linux Desktop: [Flatpak](https://flathub.org/apps/net.mkiol.Jupii)
- Sailfish OS: [OpenRepos](https://openrepos.net/content/mkiol/jupii)

## Building from sources

### Flatpak

```
git clone <git repository url>

cd Jupii
python3 tools/update_flatpak_ytdlp.py

cd flatpak

flatpak-builder --user --install-deps-from=flathub --repo="/path/to/local/flatpak/repo" "/path/to/output/dir" net.mkiol.Jupii.yaml
```

### Sailfish OS

```
git clone <git repository url>

cd Jupii
mkdir build
cd build

sfdk config --session specfile=../sfos/harbour-jupii.spec
sfdk config --session target=SailfishOS-4.4.0.58-aarch64
sfdk cmake ../ -DCMAKE_BUILD_TYPE=Release -DWITH_SFOS=ON
sfdk package
```

### Linux (direct build)

```
git clone <git repository url> jupii

cd jupii
mkdir build
cd build

cmake ../ -DCMAKE_BUILD_TYPE=Release -DWITH_DESKTOP=ON
make
```

## Contributing to Jupii

Any contribution is very welcome!

Project is hosted both on [GitHub](https://github.com/mkiol/jupii) and [GitLab](https://gitlab.com/mkiol/jupii).
Feel free to make a PR/MR, report an issue or reqest for new feature on the platform you prefer the most.

### Translations

Translation files in Qt format are in `translations` directory.

Preferred way to contribute translation is via [Transifex service](https://www.transifex.com/mkiol/jupii),
but if you would like to make a direct PR, please do it.

## How to support

If you find **Jupii** useful and would like to support this project,
please consider doing one or two of the following:

- Give a &#11088; on [GitHub](https://github.com/mkiol/jupii) or/and [GitLab](https://gitlab.com/mkiol/jupii).
- Write a review in your applications manager app (Discover, Software or any other).
- Tell others about this app by mentioning it on social media.
- If you have spare money, make a small donation via [Liberapay](https://liberapay.com/mkiol/donate).

## Libraries

**Jupii** relies on following open source projects:

- [Qt](https://www.qt.io/)
- [Kirigami2](https://api.kde.org/frameworks/kirigami/html/index.html)
- [QHTTPServer](https://github.com/nikhilm/qhttpserver)
- [npupnp](https://framagit.org/medoc92/npupnp)
- [Libupnpp](https://framagit.org/medoc92/libupnpp)
- [TagLib](http://taglib.org/)
- [FFmpeg](https://ffmpeg.org/)
- [Lame](https://lame.sourceforge.io/)
- [x264](https://www.videolan.org/developers/x264.html)
- [Gumbo](https://github.com/google/gumbo-parser)
- [yt-dlp](https://github.com/yt-dlp/yt-dlp)
- [ytmusicapi](https://github.com/sigma67/ytmusicapi)
- [EasyEXIF](https://github.com/mayanklahiri/easyexif)
- [AudioTube](https://github.com/KDE/audiotube)
- [{fmt}](https://fmt.dev)

## License

**Jupii** is an open source project. Source code is released under the
[Mozilla Public License Version 2.0](https://www.mozilla.org/MPL/2.0/).

