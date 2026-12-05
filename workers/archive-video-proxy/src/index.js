const VIDEO_ORIGINAL = "https://kanzashi-movie-wup.cdn.nintendo.net/m/";
const WAYBACK = "https://web.archive.org/web/";
const VIDEO_NAME = /^[0-9a-f]{64}\.mp4$/i;
const CAPTURE_TIME = /^\d{14}$/;

function corsHeaders() {
  return {
    "Access-Control-Allow-Origin": "*",
    "Access-Control-Allow-Methods": "GET, HEAD, OPTIONS",
    "Access-Control-Allow-Headers": "Range, If-Range",
    "Access-Control-Expose-Headers": "Accept-Ranges, Content-Length, Content-Range",
    "Cross-Origin-Resource-Policy": "cross-origin",
  };
}

export default {
  async fetch(request) {
    const url = new URL(request.url);
    if (request.method === "OPTIONS")
      return new Response(null, { status: 204, headers: corsHeaders() });
    if (request.method !== "GET" && request.method !== "HEAD")
      return new Response("Method not allowed", { status: 405, headers: corsHeaders() });

    const videoMatch = /^\/(\d{14})\/([0-9a-f]{64}\.mp4)$/i.exec(url.pathname);
    if (!videoMatch || !CAPTURE_TIME.test(videoMatch[1]) || !VIDEO_NAME.test(videoMatch[2]))
      return new Response("Unknown archived video", { status: 404, headers: corsHeaders() });

    const target = WAYBACK + videoMatch[1] + "id_/" + VIDEO_ORIGINAL + videoMatch[2].toLowerCase();
    const headers = new Headers({ "Accept-Encoding": "identity" });
    const range = request.headers.get("Range");
    const ifRange = request.headers.get("If-Range");
    if (range) headers.set("Range", range);
    if (ifRange) headers.set("If-Range", ifRange);

    let upstream;
    try {
      upstream = await fetch(target, {
        method: request.method,
        headers,
        redirect: "follow",
      });
    } catch (_) {
      return new Response("Archived video source unavailable", { status: 502, headers: corsHeaders() });
    }

    const responseHeaders = new Headers(upstream.headers);
    for (const [name, value] of Object.entries(corsHeaders())) responseHeaders.set(name, value);
    responseHeaders.set("Content-Type", "video/mp4");
    responseHeaders.set("Accept-Ranges", "bytes");
    responseHeaders.set("Cache-Control", "public, max-age=1800");
    responseHeaders.delete("Set-Cookie");
    responseHeaders.delete("Content-Encoding");

    return new Response(request.method === "HEAD" ? null : upstream.body, {
      status: upstream.status,
      statusText: upstream.statusText,
      headers: responseHeaders,
    });
  },
};
