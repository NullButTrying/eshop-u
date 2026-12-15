/*
 * Host shims for NUSspli's standalone-app symbols.
 *
 * The NUSspli engine sources still reference the standalone app's UI, input,
 * lifecycle and localisation layers. In the eShop-U plugin there is no such
 * layer: the storefront is the UI. These definitions satisfy the linker with
 * inert, safe behaviour. Prototypes come from the real NUSspli headers so a
 * signature drift fails the compile.
 *
 * Ticket policy: the ticket-generation dialogs always answer "no" (return 0),
 * so NUSspli's ticket-generator path exits without creating anything.
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <input.h>
#include <localisation.h>
#include <menu/engineFrames.h>
#include <menu/filebrowser.h>
#include <menu/utils.h>
#include <queue.h>
#include <state.h>
#include <titles.h>
#include <ui.h>

/* ---- input ---- */
VPADStatus vpad;
void SWKBD_Shutdown(void) {}

/* ---- app lifecycle: the host (eShop) owns it ---- */
bool AppRunning(bool mainthread) { (void) mainthread; return queueShouldContinue(); }
void enableShutdown(void) {}
void disableShutdown(void) {}
void exitToHome(bool ask) { (void) ask; /* never leave the host applet from the engine */ }

/* ---- localisation: identity ---- */
bool locLoadLanguage(const char *langFile) { (void) langFile; return true; }
void locCleanUp(void) {}
const char *localise(const char *msg) { return msg; }

/* ---- UI: no-ops, errors go to the host log ---- */
void addToScreenLog(const char *str, ...) { (void) str; }
ErrorOptions showErrorDialog(const char *text, ErrorOptions option) {
    (void) option; queueReportError(text); return (ErrorOptions) 0;
}
void showErrorFrame(const char *text) { queueReportError(text); }
void showFinishedScreen(const char *titleName, FINISHING_OPERATION op) { (void) titleName; (void) op; }
const char *prettyDir(const char *dir) { return dir; }
void showStatusFrame(const char *line0, const char *line1, bool bar, int logLine) {
    (void) line0; (void) line1; (void) bar; (void) logLine;
}
void drawMcpProgressFrame(void *ctx) { (void) ctx; }
bool showNetworkError(const char *err) { queueReportError(err); return false; /* never "retry" via UI */ }
ErrorOptions showTicketConfirmDialog(uint64_t titleID) { (void) titleID; return (ErrorOptions) 0; /* refuse */ }
void showTicketGeneratedDialog(const char *dir) { (void) dir; }
char *fileBrowserMenu(bool installMenu, bool allowNoIntro) { (void) installMenu; (void) allowNoIntro; return NULL; }

void *uiShowOverlay(const char *text) { (void) text; return NULL; }
void uiHideOverlay(void *overlay) { (void) overlay; }
void uiPump(UiWaitFrame frame, void *ctx) { (void) frame; (void) ctx; }
void uiPauseRenderer(void) {}
void uiResumeRenderer(void) {}

/* The storefront has no NUSspli renderer. These callbacks are intentionally
   inert; transfer progress is published through the host status ABI instead. */
void drawDownloadProgressFrame(void *ctx) { (void) ctx; }
void showNoSpaceOverlay(NUSDEV dev) { (void) dev; }
void uiPresentFrame(void) {}

/* ---- built-in title database: the storefront supplies the catalogue ---- */
const TitleEntry *getTitleEntries(TITLE_CATEGORY cat) { (void) cat; return NULL; }
size_t getTitleEntriesSize(TITLE_CATEGORY cat) { (void) cat; return 0; }
