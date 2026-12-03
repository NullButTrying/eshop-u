#pragma once
// Background check for new global news while the Wii U Menu is open. When there is news the
// user has not seen, the GamePad HOME button LED lights up (like the original SpotPass notices).
// It turns off when the store page reports the news as seen.

void news_watch_start();                 // Wii U Menu started
void news_watch_stop();                  // the app is closing (joins the thread)
void news_mark_seen(const char *rev);    // called by the local server (/__plugin__/newsseen)
