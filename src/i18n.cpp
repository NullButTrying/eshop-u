#include "i18n.h"
#include "config.h"

#include <coreinit/userconfig.h>
#include <nn/sl/sl_cpp.h>

#include <cstdio>
#include <cstring>

static const char *const LANG_CODES[LANG_COUNT] = {
    "es", "en", "fr", "de", "it", "pt", "nl", "ja"
};

static const char *const LANG_NAMES[LANG_COUNT] = {
    "Español", "English", "Français", "Deutsch", "Italiano", "Português", "Nederlands", "日本語 (Japanese)"
};

static char s_consoleLang[8] = "en";
static bool s_consoleLangReady = false;

int lang_index(const char *code) {
    if (!code || !code[0]) return -1;
    for (int i = 0; i < LANG_COUNT; i++) {
        if (strcmp(code, LANG_CODES[i]) == 0) return i;
    }
    return -1;
}

bool lang_valid(const char *code) {
    return lang_index(code) >= 0;
}

const char *lang_code(int idx) {
    if (idx < 0 || idx >= LANG_COUNT) return "en";
    return LANG_CODES[idx];
}

const char *lang_name(int idx) {
    if (idx < 0 || idx >= LANG_COUNT) return "English";
    return LANG_NAMES[idx];
}

static const char *map_sys_lang(uint32_t sysLang) {
    switch (sysLang) {
        case nn::sl::Japanese:   return "ja";
        case nn::sl::English:    return "en";
        case nn::sl::French:     return "fr";
        case nn::sl::German:     return "de";
        case nn::sl::Italian:    return "it";
        case nn::sl::Spanish:    return "es";
        case nn::sl::Dutch:      return "nl";
        case nn::sl::Portuguese: return "pt";
        default:                 return "en"; // unsupported console language -> English
    }
}

const char *detect_console_lang() {
    alignas(0x40) static UCSysConfig s_ucCfg;
    alignas(0x40) static uint32_t s_ucLang = nn::sl::English;

    memset(&s_ucCfg, 0, sizeof(s_ucCfg));
    strcpy(s_ucCfg.name, "cafe.language");
    s_ucCfg.access   = 0x777;
    s_ucCfg.dataType = UC_DATATYPE_UNSIGNED_INT;
    s_ucCfg.dataSize = sizeof(s_ucLang);
    s_ucLang         = nn::sl::English;
    s_ucCfg.data     = &s_ucLang;

    const char *detected = "en";
    UCHandle h = UCOpen();
    if (h >= 0) {
        if (UCReadSysConfig(h, 1, &s_ucCfg) == UC_ERROR_OK && s_ucCfg.error == UC_ERROR_OK) {
            detected = map_sys_lang(s_ucLang);
        }
        UCClose(h);
    }
    snprintf(s_consoleLang, sizeof(s_consoleLang), "%s", detected);
    s_consoleLangReady = true;
    return s_consoleLang;
}

const char *console_lang_cached() {
    if (!s_consoleLangReady) return "en";
    return s_consoleLang;
}

int current_lang_idx() {
    int idx = lang_index(g_cfg.lang);
    return idx >= 0 ? idx : LANG_EN;
}

static const char *const STRINGS[STR_COUNT][LANG_COUNT] = {
    [STR_CFG_ENABLED] = {
        "Activar eShop-U",
        "Enable eShop-U",
        "Activer eShop-U",
        "eShop-U aktivieren",
        "Attiva eShop-U",
        "Ativar eShop-U",
        "eShop-U inschakelen",
        "eShop-Uを有効にする"
    },
    [STR_CFG_OVERRIDE] = {
        "Reemplazar también la eShop de Nintendo (sin Inkay)",
        "Also replace Nintendo eShop (without Inkay)",
        "Remplacer aussi l'eShop Nintendo (sans Inkay)",
        "Auch Nintendo eShop ersetzen (ohne Inkay)",
        "Sostituisci anche Nintendo eShop (senza Inkay)",
        "Substituir também a Nintendo eShop (sem Inkay)",
        "Vervang ook Nintendo eShop (zonder Inkay)",
        "ニンテンドーeショップも置き換える (Inkayなし)"
    },
    [STR_CFG_SERVER] = {
        "Servidor de la tienda (IP)",
        "Store server (IP)",
        "Serveur de la boutique (IP)",
        "Shop-Server (IP)",
        "Server del negozio (IP)",
        "Servidor da loja (IP)",
        "Winkelserver (IP)",
        "ショップのサーバー (IP)"
    },
    [STR_CFG_SERVER_STUB] = {
        "Servidor: %s (cámbialo en la tienda o en el ini)",
        "Server: %s (change it in the store or ini)",
        "Serveur : %s (modifiez-le dans la boutique ou l'ini)",
        "Server: %s (im Shop oder in der ini ändern)",
        "Server: %s (cambialo nel negozio o nell'ini)",
        "Servidor: %s (mude na loja ou no ini)",
        "Server: %s (wijzig in de winkel of ini)",
        "サーバー: %s (ショップまたはiniで変更)"
    },
    [STR_CFG_PORT] = {
        "Puerto del servidor",
        "Server port",
        "Port du serveur",
        "Server-Port",
        "Porta del server",
        "Porta do servidor",
        "Serverpoort",
        "サーバーポート"
    },
    [STR_CFG_BGM] = {
        "Música de fondo",
        "Background music",
        "Musique de fond",
        "Hintergrundmusik",
        "Musica di sottofondo",
        "Música de fundo",
        "Achtergrondmuziek",
        "BGM"
    },
    [STR_BGM_AUTO] = {
        "Automática (temporada)",
        "Automatic (seasonal)",
        "Automatique (saison)",
        "Automatisch (Saison)",
        "Automatica (stagione)",
        "Automática (temporada)",
        "Automatisch (seizoen)",
        "自動 (季節)"
    },
    [STR_BGM_MAIN] = {
        "Principal",
        "Main",
        "Principale",
        "Hauptmusik",
        "Principale",
        "Principal",
        "Hoofdmuziek",
        "メイン"
    },
    [STR_BGM_SETTING] = {
        "Configuración",
        "Settings",
        "Paramètres",
        "Einstellungen",
        "Impostazioni",
        "Configurações",
        "Instellingen",
        "設定"
    },
    [STR_BGM_BOOT] = {
        "Inicio",
        "Start-up",
        "Démarrage",
        "Start",
        "Avvio",
        "Início",
        "Opstarten",
        "起動"
    },
    [STR_CFG_LANG] = {
        "Idioma",
        "Language",
        "Langue",
        "Sprache",
        "Lingua",
        "Idioma",
        "Taal",
        "言語"
    },
    [STR_CFG_REBUILD] = {
        "Volver a leer los juegos instalados al cerrar",
        "Rescan installed games on close",
        "Rechercher les jeux installés à la fermeture",
        "Installierte Spiele beim Schließen neu einlesen",
        "Rileggi i giochi installati alla chiusura",
        "Reler os jogos instalados ao fechar",
        "Geïnstalleerde spellen opnieuw scannen bij sluiten",
        "閉じる時にインストール済みソフトを再読み込み"
    },
    [STR_CFG_FOOTER] = {
        "eShop-U v1.4.2 - más opciones en la tienda: Configuración",
        "eShop-U v1.4.2 - more options in the store: Settings",
        "eShop-U v1.4.2 - plus d'options dans la boutique : Paramètres",
        "eShop-U v1.4.2 - mehr Optionen im Shop: Einstellungen",
        "eShop-U v1.4.2 - altre opzioni nel negozio: Impostazioni",
        "eShop-U v1.4.2 - mais opções na loja: Configurações",
        "eShop-U v1.4.2 - meer opties in de winkel: Instellingen",
        "eShop-U v1.4.2 - その他の設定はショップ内の「設定」へ"
    },
    [STR_NOTE_ASSETS_READY] = {
        "eShop-U: aspecto original de la eShop listo",
        "eShop-U: original eShop look ready",
        "eShop-U : apparence originale de l'eShop prête",
        "eShop-U: originales eShop-Design bereit",
        "eShop-U: aspetto originale dell'eShop pronto",
        "eShop-U: visual original da eShop pronto",
        "eShop-U: originele eShop-stijl gereed",
        "eShop-U: 元のeShopのデザイン準備完了"
    },
    [STR_NOTE_PREPARE] = {
        "eShop-U: preparando la lista de juegos...",
        "eShop-U: preparing game list...",
        "eShop-U : préparation de la liste des jeux...",
        "eShop-U: Spieleliste wird vorbereitet...",
        "eShop-U: preparazione elenco giochi...",
        "eShop-U: preparando a lista de jogos...",
        "eShop-U: spellijst voorbereiden...",
        "eShop-U: ソフト一覧を準備中..."
    },
    [STR_NOTE_READ_ERR] = {
        "eShop-U: error al leer los juegos",
        "eShop-U: error reading games",
        "eShop-U : erreur de lecture des jeux",
        "eShop-U: Fehler beim Lesen der Spiele",
        "eShop-U: errore nella lettura dei giochi",
        "eShop-U: erro ao ler os jogos",
        "eShop-U: fout bij het lezen van spellen",
        "eShop-U: ソフトの読み込みエラー"
    },
    [STR_NOTE_READING] = {
        "eShop-U: leyendo juegos %u/%u",
        "eShop-U: reading games %u/%u",
        "eShop-U : lecture des jeux %u/%u",
        "eShop-U: lese Spiele %u/%u",
        "eShop-U: lettura giochi %u/%u",
        "eShop-U: lendo jogos %u/%u",
        "eShop-U: spellen lezen %u/%u",
        "eShop-U: ソフト読み込み中 %u/%u"
    },
    [STR_NOTE_ICONS] = {
        "eShop-U: copiando iconos %u/%u",
        "eShop-U: copying icons %u/%u",
        "eShop-U : copie des icônes %u/%u",
        "eShop-U: kopiere Symbole %u/%u",
        "eShop-U: copia icone %u/%u",
        "eShop-U: copiando ícones %u/%u",
        "eShop-U: pictogrammen kopiëren %u/%u",
        "eShop-U: アイコンをコピー中 %u/%u"
    },
    [STR_NOTE_SIZES] = {
        "eShop-U: midiendo el tamaño de los juegos %u/%u",
        "eShop-U: measuring game sizes %u/%u",
        "eShop-U : mesure de la taille des jeux %u/%u",
        "eShop-U: messe Spielgrößen %u/%u",
        "eShop-U: calcolo dimensioni giochi %u/%u",
        "eShop-U: medindo o tamanho dos jogos %u/%u",
        "eShop-U: spelgroottes meten %u/%u",
        "eShop-U: ソフト容量を計測中 %u/%u"
    },
    [STR_NOTE_LIST_READY] = {
        "eShop-U: lista de juegos lista (%d)",
        "eShop-U: game list ready (%d)",
        "eShop-U : liste des jeux prête (%d)",
        "eShop-U: Spieleliste bereit (%d)",
        "eShop-U: elenco giochi pronto (%d)",
        "eShop-U: lista de jogos pronta (%d)",
        "eShop-U: spellijst gereed (%d)",
        "eShop-U: ソフト一覧の準備完了 (%d)"
    },
    [STR_NOTE_LIST_FAIL] = {
        "eShop-U: no se pudo leer la lista de juegos",
        "eShop-U: could not read game list",
        "eShop-U : impossible de lire la liste des jeux",
        "eShop-U: Spieleliste konnte nicht gelesen werden",
        "eShop-U: impossibile leggere l'elenco giochi",
        "eShop-U: não foi possível ler a lista de jogos",
        "eShop-U: kan spellijst niet lezen",
        "eShop-U: ソフト一覧を読み込めませんでした"
    }
};

const char *tr(StrKey key) {
    if (key < 0 || key >= STR_COUNT) return "";
    int l = current_lang_idx();
    const char *s = STRINGS[key][l];
    return (s && s[0]) ? s : STRINGS[key][LANG_EN];
}
