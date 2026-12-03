# Hosting your store on the internet

The store page is a **static site**: the `shop/` folder as it is. Everything the console needs (Mii, music, downloads to the SD card) is done by the plugin inside the eShop, so a public store does not need your PC.

The static hosting options below serve the catalog, page and files. Reviews, the admin portal and user management need `server/shop_server.py` running somewhere (see [OWN_SERVER.md](OWN_SERVER.md)).

## Requirements for any host

- The Wii U eShop does not understand modern HTTPS: the store must be served over **plain HTTP**, with no redirect to HTTPS.
- `*.github.io` and `*.pages.dev` always redirect to HTTPS, so they do not work as they are.
- The full URL `http://<domain>/ninja/wood_index.html?` must fit in 58 characters: the domain (with the port, if any) can be **28 characters at most**. For example `eshopu.net` or `shop.mydomain.com`.

## Free, no domain: surge.sh

`*.surge.sh` subdomains are served over plain HTTP, so the eShop opens them directly.

1. Install Node.js (https://nodejs.org).
2. From the project folder: `npx surge ./shop mystore.surge.sh`. The first time it asks for an email and password to create your surge account. Pick a free name (`eshop-u.surge.sh` is the project's default store).
3. On each console, in `sd:/wiiu/eshop-u.ini`: `server=mystore.surge.sh` and `port=80`.
4. To update the store, repeat step 2.

Other free options: a free subdomain (eu.org or is-a.dev) pointed at GitHub Pages with "Enforce HTTPS" turned off.

## Your own domain (Cloudflare)

1. **Domain:** buy one (about 10 USD a year), at Cloudflare Registrar or elsewhere, and move its DNS to Cloudflare.
2. **Cloudflare account** (free): add the domain.
3. **Workers & Pages → Create → Pages → Upload assets** (or connect a GitHub repository). Upload the **contents** of `shop/`, so that `catalog.json`, `ninja/`, `files/`, `img/` and `_headers` are at the root of the site.
4. In the Pages project: **Custom domains → Set up a custom domain** with your domain.
5. On the domain, **SSL/TLS → Edge Certificates**, turn off:
   - **Always Use HTTPS**
   - **HSTS**
   - **Automatic HTTPS Rewrites**
6. From the PC, check that `http://your-domain/catalog.json` answers without redirecting. In PowerShell, `curl.exe -I http://your-domain/catalog.json` must give `200`, not `301`.

## On each console

In `sd:/wiiu/eshop-u.ini`:

```
server=your-domain
port=80
```

Copy `eshop-u.wps` to `sd:/wiiu/environments/aroma/plugins/`. Inkay (Pretendo) is also needed: it is what lets the eShop open.

## Adding programs

Use the admin portal (see [OWN_SERVER.md](OWN_SERVER.md)), or the command line:

```
python tools/add_app.py C:\path\myapp.wuhb --id myapp --name "My App" --dest apps --icon icon.png --banner banner.png --screens shot1.png shot2.png --desc "What it does"
```

- `--dest apps` for `.wuhb` / `.rpx`. They go to `sd:/wiiu/apps` and appear on the Wii U Menu.
- `--dest plugins` for `.wps`. They go to the Aroma plugins folder and load after a restart.
- The script copies the file to `shop/files/` and the images to `shop/img/<id>/`, and computes the SHA-256 the plugin checks after downloading.
- Then upload the `shop/` folder to your host again.
- Only publish homebrew you made, or whose license allows redistribution (include its credits).

## Security

- The plugin only downloads files from the server set in `server=`, only into `wiiu/apps` or the Aroma plugins folder, only `.wuhb` / `.rpx` / `.wps` (and homebrew WUP packages), and checks the SHA-256.
- With the default `proxy=1`, the plugin's local server listens on `127.0.0.1` only, so other devices on the network cannot reach it.
