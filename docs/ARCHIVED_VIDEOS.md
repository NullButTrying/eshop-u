# Archived video shelf

The Homebrew catalog remains the shop's software catalog. Archived Nintendo eShop trailers live in a separate **Archived Videos** shelf at the bottom of the home page.

## Source and playback

`shop/archived-videos.json` contains movie titles, genre labels, Nintendo CDN artwork URLs, and MP4 stream identifiers. Its `captures` map gives each MP4's Wayback timestamp and size. The video bytes are not stored in this repository. The static shop streams requested byte ranges through the `eshop-u-archive-stream` Cloudflare Worker, allowing playback and seeking without downloading the full movie first. The local Python server can also stream ranges at `/ninja/wayback/<sha256>.mp4`.

Video catalog cover JPEGs are packaged under `shop/archive-thumbs/` and served from the same site origin so the Wii U browser does not need to contact Nintendo's legacy image CDN or Wayback directly.

The browser preview is available at `/preview.html`. It embeds the same 1280×720 shop page and scales it to fit a desktop or mobile screen. Static video streaming requires an internet connection.

## Playback troubleshooting

Some archived videos may take longer to start and then fail with error `11-2052`. On the video page, change **Quality** and select **Play / retry** again. Try **Low** first when **High** is selected because the low-quality stream is smaller; if it is already set to Low, try High. This is a workaround to test when a stream is slow or unreliable, not a guarantee that every video will play.

## Refreshing the metadata

Run the importer with a source ZIP containing archived video metadata:

```powershell
python tools/import_archived_videos.py C:\path\to\source.zip
```

The importer keeps only MP4 files with a successful Wayback capture, and writes a compact client catalog plus a server-side capture index. It does not extract video media.
