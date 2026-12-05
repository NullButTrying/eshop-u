# Running your own eShop-U server

This is **optional**. With no setup, the plugin already uses the default store `eshop-u.surge.sh`, and the console needs nothing else: no PC and no Python.

A server of your own is for a store with your own apps, users and reviews. The Wii U then loads the page, the catalog, the programs, the prices and the reviews from it, and it needs a PC with Python 3.

The GitHub release includes `eshop-u-server-v1.4.5.zip` with the runnable server, storefront files, admin portal, and guides. Extract the ZIP and run the command below from its folder.

With your own server, global apps and news from the default store are also added to your store; your `/admin` manages only your own server.

Reviews of your own programs stay on your server. Homebrew App Store apps and the default store's global apps always use the global reviews, shared by every console, even in your store.

## 1. Start the server

On the PC (with Python 3), from the project folder:

```
python server/shop_server.py          # port 80
python server/shop_server.py 8080     # another port
```

What it serves:

| Path | What it is |
|---|---|
| `shop/ninja/` | The store page (no need to change it) |
| `shop/catalog.json` | Your catalog: programs, prices, news |
| `shop/files/` | The files that are downloaded (`.wuhb`, `.rpx`, `.wps`) |
| `shop_cache/reviews.json` | Reviews written by your store's users (created automatically) |

For consoles outside your home to connect, open the port on your router or use a domain. The connection is plain HTTP.

## 2. Admin portal

With the server running, open **`http://localhost/admin`** on the server PC.

- **First time:** create the admin password (8 characters or more). It can only be created from that PC.
- **After that:** you can sign in from any device on your network, at `http://<PC IP>/admin`.

What the portal does:

| Section | What it does |
|---|---|
| Overview | Users, active today, downloads, reviews, and the latest downloads |
| Users | Every console that opens the store (account, Mii, IP, visits). **Block**: the store shows them a notice and they cannot download or write reviews. You can also block the whole console (its IP) |
| Programs | Add, edit or remove programs: upload the `.wuhb`, `.rpx` or `.wps`, icon, banner and screenshots. Set price, version, release date, genre, license, website, category, featured status and icon shape |
| News | Publish, edit and delete news |
| Reviews | Read and delete reviews |
| Store | Store name, a notice shown when the store opens (for example, maintenance), and the password |

Changes are saved to `shop/catalog.json`, and consoles see them the next time they open the store. User data, statistics and the password (only its hash) are kept in `shop_cache/`, which is never published.

The portal's interface is in English.

For program artwork, the portal recommends a **512×512 square icon** or a **512×300 wide icon** (1024×1024 or 1024×600 for best quality), a **1280×330 banner**, and **1280×720 screenshots**. Select the icon shape when adding or editing a program. The Homebrew App Store artwork is classified from its image dimensions automatically.

The storefront also supports dark mode and the orange, blue, green, Pretendo purple and Protarium red accent themes. Users can choose these in **Settings**.

The simulated balance is limited to **$100,000 USD**. In **Settings → Currency**, each console can choose a display currency; program prices and balances are converted from USD and the choice is saved on that console. Exchange rates are refreshed daily when online and cached locally. Catalog prices remain denominated in USD, and no real payment is made.

## Plugin updates

The console can check for the latest stable release of eShop-U from GitHub through the store server. When an update is available, download it from the store's settings; the plugin stages the file and applies it after the eShop applet closes. Restart the console to load the new plugin. The server needs outbound internet access to GitHub for this feature.

## 3. Adding programs to the catalog by hand

You can also edit `shop/catalog.json` directly. Each program is an entry in `"items"`:

```json
{
  "id": "my-game",
  "name": "My Game",
  "publisher": "Me",
  "price": "$2.99",
  "description": "A homebrew game I made.",
  "icon": "/img/my-game/icon.png",
  "banner": "/img/my-game/banner.png",
  "download": {
    "url": "/files/my-game.wuhb",
    "file": "my-game.wuhb",
    "dest": "apps",
    "size": 1048576,
    "sha256": "…"
  }
}
```

- **`id`**: unique; letters, numbers and hyphens only.
- **`price`**: text such as `"$2.99"`; `"price_cents": 299` also works. Without a price the program is free. Purchases use the store's simulated balance: no real money is charged.
- **`download.dest`**:
  - `"apps"` installs a `.wuhb` or `.rpx` to `sd:/wiiu/apps`.
  - `"plugins"` installs a `.wps` to the Aroma plugins folder.
- **`download.url`**: must be on your own server and start with `/`. The plugin refuses files from other sites.
- **`download.sha256`** (optional): the console checks the downloaded file against it.

Programs from the Homebrew App Store also appear automatically.

From the command line instead of the portal:

```
python tools/add_app.py C:\path\myapp.wuhb --id myapp --name "My App" --dest apps --icon icon.png --banner banner.png --screens shot1.png shot2.png --desc "What it does"
```

It copies the file to `shop/files/` and the images to `shop/img/<id>/`, and computes the SHA-256 the plugin checks after downloading.
Only publish homebrew you made, or whose license allows redistribution (include its credits).

## 4. Connect the Wii U

In the store, go to **Settings → Store server**:

1. Type the address (IP or domain) and the port.
2. Press **Connect**.

The plugin checks that the server answers with a `catalog.json` before switching, then saves it to `sd:/wiiu/eshop-u.ini` (`server=` and `port=`). Servers you used stay in the list, so you can switch back with one tap.

If a server stops working and the store does not open, change `server=` in `sd:/wiiu/eshop-u.ini` from the PC, or in the plugin menu (L + Down + SELECT).

## Versions and updates

Put `"ver": "1.2"` inside `download`. When you upload a new version and change `ver`, users with the old one see "N updates available" on the store's home page.

## Categories

Add `"category": "games"` to each program. For nicer or translated names, add to the catalog:

```json
"categories": [
  { "id": "games", "name": "Games", "i18n": { "es": { "name": "Juegos" } } },
  { "id": "tools", "name": "Tools" }
]
```

They appear on the home page, under "Categories in this store".

## Homebrew channels (WUP)

A homebrew channel packaged as a WUP is installed to the console memory or a USB drive. Declare it in the catalog like this:

```json
"download": {
  "dest": "wup",
  "dir": "mychannel",
  "base": "/files/mychannel/",
  "title_id": "0005000013374842",
  "files": ["title.tmd", "title.tik", "title.cert", "00000000.app", "00000000.h3", "00000001.app"],
  "ver": "1.0"
}
```

- The files go in `shop/files/mychannel/`. The console downloads them to `sd:/install/mychannel/` and then installs them.
- The store asks where to install: console memory or USB drive.
- Mocha must be running in Aroma.
- **Homebrew only:** the plugin reads the ID from `title.tmd` and refuses commercial game IDs (`00050000-1xxxxx00`). Use your own ID, for example one that does not end in `00`.

## What it does not do

- It cannot be used to distribute commercial games: packages with a commercial game ID are refused.

## Security

- The plugin only downloads files from the server set in `server=`, only into `wiiu/apps` or the Aroma plugins folder, only `.wuhb` / `.rpx` / `.wps` (and homebrew WUP packages), and checks the SHA-256.
- The plugin's local server listens on `127.0.0.1` only, so other devices on the network cannot reach it.
- The connection to your server is plain HTTP: the Wii U eShop cannot open modern HTTPS.
