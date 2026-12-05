# Archived video streaming proxy

This Cloudflare Worker streams a validated archived MP4 from its captured Wayback URL. It forwards byte-range requests, changes the response MIME type to `video/mp4`, and adds cross-origin media headers for the static Surge storefront.

Deploy from this directory with:

```sh
npx wrangler deploy
```

The public route accepts `/<14-digit-capture-time>/<64-character-sha256>.mp4` and permits only `GET`, `HEAD`, and CORS preflight requests.
