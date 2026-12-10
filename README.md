<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/logo/eshop-u-logo-light.svg">
    <img src="assets/logo/eshop-u-logo.svg" alt="eShop-U" width="480">
  </picture>
</p>

# eShop-U

A project to revive the original Wii U Nintendo eShop experience with homebrew content — reopening
the console's own eShop applet with homebrew apps and plugins, your installed games, news and
reviews, with the look and feel of the original store.

> Unofficial project, not affiliated with Nintendo. It does not sell or download commercial games;
> purchases use a simulated balance.

## Screenshots

Photos of eShop-U running on a Wii U GamePad.

<p align="center">
  <img src="docs/screenshots/gamepad.jpg" alt="eShop-U on the Wii U GamePad" width="640">
</p>

| | |
|:---:|:---:|
| <img src="docs/screenshots/home.jpg" alt="Home" width="400"> | <img src="docs/screenshots/categories.jpg" alt="Categories" width="400"> |
| **Home:** "Welcome to eShop-U", with featured Aroma plugins and homebrew apps. | **Categories:** Most downloaded, New Releases, For Aroma, Games and more. |
| <img src="docs/screenshots/charts.jpg" alt="Most downloaded" width="400"> | <img src="docs/screenshots/my-menu.jpg" alt="My Menu" width="400"> |
| **Search and charts:** Homebrew App Store apps with ratings, downloads and author. | **My Menu:** your Mii and account, simulated balance, wish list, ratings and history. |
| <img src="docs/screenshots/add-funds.jpg" alt="Add Funds" width="400"> | |
| **Add Funds:** a simulation only. No real money is charged, and real card numbers are refused. | |

## What it does

- Opens the native eShop applet (through Pretendo) and shows the eShop-U store instead of the error.
- **Homebrew:** your store's apps (`.wuhb`, `.rpx`) and Aroma plugins (`.wps`), plus the Homebrew App Store list. They install straight to the SD card.
- **Homebrew channels (WUP):** installed to the console memory or a USB drive. Commercial title IDs are refused.
- **Your installed games:** versions, updates, DLC and size.
- **Archived Videos:** a searchable shelf of classic eShop trailers with categories and selectable stream quality. See the [archived video guide](docs/ARCHIVED_VIDEOS.md) for playback and error 11-2052 troubleshooting.
- Wara Wara Plaza's "Nintendo eShop" button opens the program's page.
- Reviews, wish list, activity, a simulated balance, background music, and 8 languages.
- **Global reviews:** stars and comments on Homebrew App Store apps and the default store's apps are shared by every console, signed with your account and Mii.
- Dark mode and orange, blue, green, Pretendo purple, and Protarium red accent themes.
- A built-in updater can download the latest stable plugin release and stage it for a safe restart.
- **Default store** at `http://eshop-u.surge.sh`, ready with no setup, plus global apps and news for every user.
- **Your own server** with an **admin portal**: users, blocks, apps, news, reviews, and a store notice.

Current plugin release: **1.4.5**. See [the release notes](CHANGELOG.md) for changes in this version.

## Requirements

- A Wii U with **Aroma**, **Mocha**, **Inkay** (Pretendo Network), and the **KernelModule** (`KernelModule.wms`) installed in the active Aroma environment's `modules` folder. `libkernel` is required by the plugin and needs the KernelModule running through WUMSLoader.

That's all: no PC, no Python and no server of your own. The plugin already comes with a default store.

For a ready-to-run PC server, download `eshop-u-server-v1.4.5.zip` from [Releases](https://github.com/eithancrea-true/eshop-u/releases), extract it, and run `python server/shop_server.py` from the extracted folder.

## Install

1. Download `eshop-u.wps` from [Releases](https://github.com/eithancrea-true/eshop-u/releases) (or build it, see below).
2. Copy it to `sd:/wiiu/environments/aroma/plugins/` and restart the console.
3. Open the eShop. It opens the default store, `eshop-u.surge.sh`, with no setup.

The first time the console is online, the plugin gets the original eShop look by itself: it downloads
the store's images (personal use, from a public archive of the original eShop) and reads the background
from the eShop applet already on your console. They are saved to `sd:/wiiu/eshop-u/img/`. To turn this
off, set `assets=0` in `sd:/wiiu/eshop-u.ini`.

## Your own store (optional)

Only if you want a store of your own, with your own apps, users and reviews. This part does need a PC
with **Python 3** running the server:

```
python server/shop_server.py      # the store, on port 80
```

Then point the console at it in the store, under **Settings → Store server** (or `server=<PC IP>` in
`sd:/wiiu/eshop-u.ini`, or the plugin menu: L + Down + SELECT). Guide: [docs/OWN_SERVER.md](docs/OWN_SERVER.md).

## Admin portal

For your own store: open `http://localhost/admin` on the server PC. The first time, create the password; this only works from that PC. After that you can sign in from any device on the network.

Guide: [docs/OWN_SERVER.md](docs/OWN_SERVER.md).

## Build

You need devkitPro with wut, WUPS, libmocha and libnotifications. Then run `make`.

On Windows with WSL:

```
wsl -d Ubuntu -- bash scripts/build-wsl.sh
```

## Credits

- [Pretendo Network](https://pretendo.network) and Inkay
- [Aroma](https://github.com/wiiu-env), the Wii U Plugin System, libmocha and NotificationModule (Maschell)
- [wut](https://github.com/devkitPro/wut) (devkitPro)
- [Homebrew App Store](https://hb-app.store) (fortheusers.org)
- Card logos: Wikimedia Commons. They are trademarks of their owners.
- Wii U and Nintendo eShop are trademarks of Nintendo. Original eShop interface artwork and sounds are **not included**: each console downloads interface images for personal use (the plugin does it, or `tools/get_assets.py` for a PC server). The archived-video shelf includes its catalog cover thumbnails.

## License

[GPL-3.0](LICENSE)

