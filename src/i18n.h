#pragma once

// Supported plugin and storefront languages (matches shop/ninja/js/i18n.js order).
enum LangId {
    LANG_ES = 0,
    LANG_EN,
    LANG_FR,
    LANG_DE,
    LANG_IT,
    LANG_PT,
    LANG_NL,
    LANG_JA,
    LANG_COUNT
};

enum StrKey {
    STR_CFG_ENABLED = 0,
    STR_CFG_OVERRIDE,
    STR_CFG_SERVER,
    STR_CFG_SERVER_STUB,
    STR_CFG_PORT,
    STR_CFG_BGM,
    STR_BGM_AUTO,
    STR_BGM_MAIN,
    STR_BGM_SETTING,
    STR_BGM_BOOT,
    STR_CFG_LANG,
    STR_CFG_REBUILD,
    STR_CFG_FOOTER,
    STR_NOTE_ASSETS_READY,
    STR_NOTE_PREPARE,
    STR_NOTE_READ_ERR,
    STR_NOTE_READING,
    STR_NOTE_ICONS,
    STR_NOTE_SIZES,
    STR_NOTE_LIST_READY,
    STR_NOTE_LIST_FAIL,
    STR_COUNT
};

// Returns index 0..LANG_COUNT-1 or -1 if code is not supported.
int lang_index(const char *code);
bool lang_valid(const char *code);
const char *lang_code(int idx);
const char *lang_name(int idx);

// Reads Wii U system language via UCReadSysConfig ("cafe.language").
// Call from plugin/menu context (never from inside the eShop process); cached for /ping.
const char *detect_console_lang();
const char *console_lang_cached();

// Active language index from g_cfg.lang (falls back to English).
int current_lang_idx();
const char *tr(StrKey key);
