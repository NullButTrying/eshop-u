#pragma once
/**
 * Installs Homebrew App Store packages (zip) on the SD card, the same way the App Store does:
 * manifest.install lists the files ("U: path" = always write, "G: path" = only if missing,
 * "E:" = extract). Only paths under wiiu/ are written. A record of the installed files is kept in
 * wiiu/eshop-u/installed/<package>.txt (first line = version) so the store can show and remove it.
 */
#include "sdfs.h"

#include <cstdint>

#define INSTALLED_DIR_REL "wiiu/eshop-u/installed"

// Returns true on success. err gets a short reason on failure. progress/total count uncompressed bytes.
bool zip_install(SdSession &sd, const char *zipRel, const char *pkg, const char *version, char *err, int errSize,
                 volatile uint32_t *progress, volatile uint32_t *total);

// Installed version of a package ("" if not installed). Returns false if not installed.
bool zip_installed(SdSession &sd, const char *pkg, char *version, int versionSize);

// Delete the files recorded for a package, then the record.
bool zip_remove(SdSession &sd, const char *pkg);
