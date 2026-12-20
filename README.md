# WatchRAID

An Unraid companion for Pebble. Check your array, CPU and memory from your wrist, see which containers, VMs and disks are up, and start or stop containers and VMs.

Built and tested on a Pebble Time 2 (`emery`). It also builds for every other Pebble platform, including round and black-and-white models.

<p>
  <img src="docs/main.png" width="200" alt="Main menu">
  <img src="docs/overview.png" width="200" alt="Overview">
  <img src="docs/docker.png" width="200" alt="Docker list">
  <img src="docs/confirm.png" width="200" alt="Start or stop a container">
  <img src="docs/disks.png" width="200" alt="Disks">
</p>

## What it shows

| Screen   | What you see | Buttons |
|----------|--------------|---------|
| Overview | Array state, used capacity, CPU and memory, uptime, parity check status, unread alerts and warnings | Select refreshes. It also refreshes itself every minute |
| Docker   | Every container, running first, with its status | Select to start or stop. Hold select to refresh |
| VMs      | Every VM and its state | Select to start or stop. Hold select to refresh |
| Disks    | Parity, data and cache disks with temperature and health | Hold select to refresh |

The dot next to each row works like a drive-bay light:

- **Green**: running, or spinning and healthy
- **Amber**: paused, or a disk at 50 °C or hotter
- **Red**: crashed, a disk with an error, or a disk at 60 °C or hotter
- **Grey**: stopped, or a disk that is spun down

When a start or stop finishes, the watch vibrates once and the list updates.

## Requirements

- An Unraid server with the Unraid API. It is built into Unraid 7.2 and later. On older versions, install the Unraid Connect plugin.
- A Pebble watch paired with the Pebble app on your phone.
- Your phone must be able to reach the server: on the same network, or over a VPN such as Tailscale or WireGuard. The phone makes all the requests. The watch only talks to the phone.

## Setup

1. **Create an API key.** In Unraid, go to **Settings > Management Access > API Keys** and create a key. Give it read access. If you want to start and stop containers and VMs from the watch, also give it Docker and VM control.
2. **Install WatchRAID** on the watch (see [Install on your watch](#install-on-your-watch)).
3. **Open the settings.** In the Pebble app, open WatchRAID's settings (the gear icon) and enter:
   - **Server URL**, for example `http://192.168.1.10`. You don't need to add `/graphql`, the app adds it.
   - **API key**, the key from step 1.

> [!IMPORTANT]
> **Using HTTPS?** Use the URL that uses `certificate_bundle.pem`, under **Settings > Management Access** in Unraid. This is usually a `*.myunraid.net` address. If you enter your server's plain IP or hostname with `https://`, the certificate won't match that address, and the phone will refuse to connect.

The API key is stored only on your phone. It is never sent to the watch.

## Build it yourself

### What you need

- **uv**, to install the Pebble tool
- **Python 3.10 to 3.13**, for the Pebble tool. Python 3.14 and later are not supported yet. If your system Python is newer, uv downloads a supported one for you (see below).
- **Node.js and npm**, for the phone-side JavaScript and its dependency, [Clay](https://github.com/pebble/clay)
- **Emulator libraries**: SDL2, GLib, pixman, zlib and sndio. The emulator also needs glibc 2.38 or later.

Install the system packages:

```sh
# Arch / CachyOS
sudo pacman -S uv nodejs npm sdl2-compat glib2 pixman zlib sndio

# Ubuntu 24.04+
sudo apt install nodejs npm libsdl2-2.0-0 libglib2.0-0 libpixman-1-0 zlib1g libsndio7.0
# then install uv: https://docs.astral.sh/uv/getting-started/installation/

# Fedora
sudo dnf install uv nodejs SDL2 glib2 pixman zlib sndio
```

Install the Pebble tool and SDK:

```sh
uv tool install --python 3.13 pebble-tool
pebble sdk install latest
```

### Build

```sh
npm install
pebble build
```

The watch app is written to `build/` as a `.pbw` file, named after the project folder.

### Run in the emulator

```sh
pebble install --emulator emery     # Pebble Time 2
pebble logs --emulator emery        # app and phone-side logs
```

The other emulators are `aplite`, `basalt`, `chalk`, `diorite`, `flint` and `gabbro`. To open the settings page in the emulator, run `pebble emu-app-config --emulator emery`. If an emulator stops responding, `pebble kill` stops it and `pebble wipe` resets it.

### Install on your watch

First, in the Pebble app, go to **Devices**, tap the **⋮** next to your watch, and turn on **Dev Connection**. The option only appears while the watch is connected. Then pick one of these:

```sh
# Through the Pebble cloud. Works from any network
pebble login
pebble install --cloudpebble
pebble logs --cloudpebble

# On the same Wi-Fi as your phone.
# In the Pebble app: Settings > Phone > Connectivity > Use LAN developer connection,
# then turn Dev Connection off and on, and use the IP address shown under it
pebble install --phone 192.168.1.42
pebble logs --phone 192.168.1.42
```

`--serial` does not work with the Pebble Time 2.

## How it works

```
src/c/main.c        Watch app: menus, Overview dashboard, lists, confirm screen
src/pkjs/index.js   Phone side: calls the Unraid GraphQL API and sends results to the watch
src/pkjs/config.js  Settings page (Clay): server URL and API key
resources/images/   App icon shown in the watch's launcher (25×25)
store/              Appstore icons (80×80 and 144×144)
```

- The phone sends GraphQL requests to `<server>/graphql` with an `x-api-key` header, and sends the results to the watch as AppMessages, one at a time.
- Lists are sent row by row, up to 32 rows. The phone keeps the real container and VM IDs. The watch only sends back a row number, so the IDs never go to the watch.
- If the phone doesn't answer, the watch retries a request up to 3 times before it shows an error.

## Troubleshooting

| Message | What to check |
|---------|---------------|
| Add your server URL and API key… | Open WatchRAID's settings in the Pebble app and save them |
| Can't reach the server… | The URL is wrong, or the phone isn't on the same network or VPN. Using HTTPS? See the note in [Setup](#setup) |
| API key was rejected | The key was deleted, or it doesn't have the permissions it needs |
| No Unraid API at this URL | The server doesn't have the Unraid API. Update to Unraid 7.2 or later, or install Unraid Connect |
| Phone not connected | The watch can't reach the Pebble app. Check Bluetooth, and that the Pebble app is running |
| List is out of date… | The list changed since you opened it. Hold select to refresh |

## Credits

The computer tower icon is by [Freepik](https://www.freepik.com) from [Flaticon](https://www.flaticon.com/free-icon/computer-tower_1451574).

Unraid is a trademark of Lime Technology, Inc. WatchRAID is not affiliated with or endorsed by Lime Technology.
