<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/logo/eshop-u-logo-light.svg">
    <img src="assets/logo/eshop-u-logo.svg" alt="eShop-U" width="480">
  </picture>
</p>

# eShop-U

The Wii U's own Nintendo eShop applet, reopened with your own content: homebrew apps and plugins,
your installed games, news and reviews, with the look of the original store.

> Unofficial project, not affiliated with Nintendo. It does not sell or download commercial games;
> purchases use a simulated balance.

## What it does

- Opens the native eShop applet (through Pretendo) and shows the eShop-U store instead of the error.
- **Homebrew:** your store's apps (`.wuhb`, `.rpx`) and Aroma plugins (`.wps`), plus the Homebrew App Store list. They install straight to the SD card.
- **Homebrew channels (WUP):** installed to the console memory or a USB drive. Commercial title IDs are refused.
- **Your installed games:** versions, updates, DLC and size.
- Wara Wara Plaza's "Nintendo eShop" button opens the program's page.
- Reviews, wish list, activity, a simulated balance, background music, and 8 languages.
- **Default store** at `http://eshop-u.surge.sh`, ready with no setup, plus global apps and news for every user.
- **Your own server** with an **admin portal**: users, blocks, apps, news, reviews, and a store notice.

## Requirements

- A Wii U with **Aroma**, **Mocha**, and **Inkay** (Pretendo Network).
- A PC with **Python 3** on the same network, or any host that serves plain HTTP (see [docs/HOSTING.md](docs/HOSTING.md)).

## Install

1. Build `eshop-u.wps` (see below), or download it from Releases.
2. Copy it to `sd:/wiiu/environments/aroma/plugins/`.
3. Open the eShop on the Wii U. With no setup it opens the default store, `eshop-u.surge.sh`.

To use your own store instead:

1. On the PC, from this folder:
   ```
   python tools/get_assets.py        # original eShop images, personal use (optional)
   python server/shop_server.py      # the store, on port 80
   ```
2. In `sd:/wiiu/eshop-u.ini` set `server=<PC IP>` (and `port=` if it is not 80). You can also set this from the plugin menu (L + Down + SELECT) or in the store under Settings → Store server.

## Admin portal

Open `http://localhost/admin` on the server PC. The first time, create the password; this only works from that PC. After that you can sign in from any device on the network.

Guide: [docs/OWN_SERVER.md](docs/OWN_SERVER.md).

The default store and the global apps, news and notice that every user sees are managed by the project owner with `server/global_admin.py`. See [docs/GLOBAL_ADMIN.md](docs/GLOBAL_ADMIN.md).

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
- Wii U and Nintendo eShop are trademarks of Nintendo. Nintendo's images and sounds are **not included**: `tools/get_assets.py` downloads the images for personal use.

## License

[GPL-3.0](LICENSE)

