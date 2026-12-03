# Default store and global admin panel (project owner)

The plugin opens a **default store** unless the user picks another server: `http://eshop-u.surge.sh`
(`GLOBAL_HOST` in `src/config.h`). The same site also publishes **global content**, its
`global.json` file. Every eShop-U user sees that content, whatever store they use:

- **Global apps:** they are added to every store's catalog, marked as global and downloaded from the global site.
- **Global news:** shown first in the News list.
- **Global notice:** shown once to everyone when the store opens (e.g. "new plugin version").

**New news alert:** while the Wii U Menu is open, the plugin checks `global.json` every 10 minutes
(the `news_rev` field). When there are news the user has not seen, the GamePad HOME button light
pulses blue. Opening the store turns it off, and the News button shows the original glowing dot
until the news list is opened.

A store whose `catalog.json` has `"site": "eshop-u.surge.sh"` is the global site itself and does not merge it twice.

There are two admin panels:

| Panel | Who | What it manages |
|---|---|---|
| `server/global_admin.py` | The eShop-U owner | The default store and the global apps, news and notice for **all** users |
| `/admin` of `server/shop_server.py` | Each server owner | Only **their own** store: users, blocks, apps, news, reviews |

## Using the global panel

```
python server/global_admin.py        # http://127.0.0.1:8600/admin (this PC only)
```

1. The first time, create the panel password.
2. **Global programs** / **Global news** / **Default store**: same editor as the store portal (upload `.wuhb`, `.rpx`, `.wps` and images).
3. **Publish**: builds the static site in `global/out/` and uploads it with [surge.sh](https://surge.sh) (free).

Before the first publish, sign in to surge yourself in a terminal (creates the free account the first time):

```
npx surge login
```

The data lives in `global/` (not committed): `catalog.json`, `files/`, `img/`, the password hash in `cache/`,
and the last published copy in `out/`. The first run starts from `shop/catalog.json`.

## Notes

- New surge.sh sites redirect `http://` to `https://`, and the Wii U cannot open HTTPS. **Publish** sets the
  site back to plain HTTP (`npx surge eshop-u.surge.sh config --force http`), and the status check warns if it redirects.
- Surge asks you to verify the account's email to keep the site online.

- The default store is a static site: it has no reviews, user list or blocks (those need `server/shop_server.py`).
- Nintendo's images from `tools/get_assets.py` are **never published**, so the default store shows without them.
- Only publish homebrew you made or whose license allows redistribution.
- To use another address, change `GLOBAL_HOST` in `src/config.h` and rebuild the plugin, and start the panel with `ESHOPU_GLOBAL=<address>`.
