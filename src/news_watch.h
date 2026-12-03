#pragma once
// Background check for new global news while the Wii U Menu is open. When there is news the
// user has not seen, the GamePad HOME button LED blinks (like the original SpotPass notices).

void news_watch_start();                 // Wii U Menu started
void news_watch_stop();                  // the app is closing (joins the thread)
void news_mark_seen(const char *rev);    // called by the local server (/__plugin__/newsseen)
void news_watch_pause(bool paused);      // the Wii U Menu gave the screen to an applet / got it back
