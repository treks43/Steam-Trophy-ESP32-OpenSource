/*
 * Steam Trophy ESP32-S3 Display — Open-Source Edition (v1.0.0)
 * ------------------------------------------------------------
 * MIT-licensed, open-source drop-in firmware for the ESP32-S3 Nano +
 * 0.96" 128x64 SSD1306 OLED Steam Trophy hardware build.
 *
 * Key Highlights:
 *  - Unlimited library size: streams GetOwnedGames to LittleFS (/og.json) and
 *    parses 1 game at a time (< 2 KB RAM used even for 1,000+ games).
 *  - Unlimited achievement cache in LittleFS (/ach_cache.bin) — no 200-game cap.
 *  - Zero-RAM streaming parser for GetPlayerAchievements (handles 1,000+ ach games).
 *  - Includes unvetted/free titles (&skip_unvetted_apps=false&include_free_sub=true)
 *    plus an optional Extra AppIDs field for Steam Family Sharing games.
 *  - Built-in Web UI with live scan progress, completed games list, Wi-Fi update,
 *    and customizable screens/metrics.
 *
 * Hardware Wiring (ESP32-S3 Nano -> SSD1306 128x64 I2C OLED):
 *   D8 (GPIO 17) -> SDA
 *   D9 (GPIO 18) -> SCL
 *   3.3V         -> VCC
 *   GND          -> GND
 *
 * Required Libraries (Arduino IDE Library Manager):
 *   - Adafruit SSD1306
 *   - Adafruit GFX Library
 *   - ArduinoJson (v7.x)
 */

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <LittleFS.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <ArduinoJson.h>
#include <vector>
#include <map>
#include <algorithm>

// ======================== HARDWARE CONFIG ========================
#if defined(ARDUINO_NANO_ESP32)
  #define I2C_SDA_PIN D8
  #define I2C_SCL_PIN D9
#else
  #define I2C_SDA_PIN 17
  #define I2C_SCL_PIN 18
#endif

#define SCREEN_WIDTH  128
#define SCREEN_HEIGHT 64
#define OLED_RESET    -1

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
WebServer server(80);

// ======================== CONSTANTS ==============================
static const char* FW_VERSION = "1.0.0";
static const char* AP_SSID    = "SteamTrophy_Setup";
static const char* AP_PASS = "Steam1234";
static const char* HOSTNAME = "SteamDisplayS3";

static const char* CONFIG_PATH = "/config.json";
static const char* OG_PATH     = "/og.json";
static const char* CACHE_PATH  = "/ach_cache.bin";

static const uint32_t CACHE_MAGIC   = 0x53544143UL; // "STAC"
static const uint16_t CACHE_VERSION = 1;

static const unsigned long FETCH_INTERVAL_MS  = 120000UL; // 2 minutes
static const int           ACH_BATCH_SIZE     = 25;       // games checked per cycle
static const unsigned long ACH_DELAY_MS       = 150UL;    // polite delay between Steam calls
static const int           MAX_SCREENS        = 10;
static const int           NUM_METRICS        = 13;

// ======================== METRIC DEFINITIONS =====================
enum MetricId {
  M_USERNAME = 0,
  M_STEAM_LEVEL,
  M_TOTAL_GAMES,
  M_PLAYED_GAMES,
  M_GAME_BACKLOG,
  M_PLAYTIME,
  M_AVG_PLAYTIME,
  M_COMPLETED_GAMES,
  M_BADGES,
  M_XP,
  M_FRIENDS,
  M_FRIENDS_ONLINE,
  M_MOST_PLAYED
};

static const char* METRIC_KEYS[NUM_METRICS] = {
  "Username", "SteamLevel", "TotalGames", "PlayedGames", "GameBacklog",
  "Playtime", "AveragePlaytime", "CompletedGames", "Badges", "XP",
  "Friends", "FriendsOnline", "MostPlayedGames"
};

struct MetricConfig {
  bool    enabled;
  uint8_t screen;    // 1..10
  uint8_t placement; // 1..4
  uint8_t size;      // 0 = Default, 1 = Big
};

struct AppConfig {
  String       wifiSsid;
  String       wifiPass;
  String       apiKey;
  String       steamId;
  uint16_t     screenIntervalSec; // >= 5
  uint8_t      screenCount;       // 1..10
  bool         scanPlayedOnly;    // skip 0-playtime games during achievement scan
  String       extraAppIds;       // optional comma-separated AppIDs (e.g. Steam Family games)
  String       screenNames[MAX_SCREENS];
  MetricConfig metrics[NUM_METRICS];
};

// ======================== GAME & CACHE STRUCTS ===================
struct GameEntry {
  uint32_t appid;
  uint32_t playtime;    // minutes (playtime_forever)
  uint32_t lastMinutes; // playtime when achievements were last checked
  bool     hasStats;    // has_community_visible_stats
  bool     checked;
  bool     completed;
};

struct __attribute__((packed)) CacheHeader {
  uint32_t magic;
  uint16_t version;
  uint16_t reserved;
  uint32_t count;
};

struct __attribute__((packed)) CacheRecord {
  uint32_t appid;
  uint32_t lastMinutes;
  uint8_t  checked;
  uint8_t  completed;
  uint16_t reserved;
};

struct TopGame {
  uint32_t appid;
  String   name;
  uint32_t minutes;
};

// ======================== GLOBAL STATE ===========================
AppConfig cfg;

bool     apModeActive     = false;
bool     littleFsOk       = false;
bool     ownedGamesOk     = false;
bool     isFetching       = false;
bool     forceRefreshFlag = false;
bool     forceRescanFlag  = false;

String   lastErrorMsg     = "";
uint32_t currentScreenIdx = 0; // 0-based
unsigned long lastScreenSwitchMs = 0;
unsigned long lastFetchMs        = 0;

// Steam Stats
String   statUsername      = "--";
int      statSteamLevel    = 0;
int      statTotalGames    = 0;
int      statPlayedGames   = 0;
int      statBacklog       = 0;
uint64_t statTotalMinutes  = 0;
float    statAvgHours      = 0.0f;
int      statCompleted     = 0;
int      statBadges        = 0;
int      statXP            = 0;
int      statFriends       = 0;
int      statFriendsOnline = 0;
TopGame  topGames[4];

int      statScannableTotal   = 0;
int      statScannableChecked = 0;

std::vector<GameEntry> gamesList;
std::map<uint32_t, String> extraAppNames;

// Forward declarations
class AchCounterStream;
bool saveConfig();
void drawCurrentScreen();
void serviceBackground();
int  httpsGetFiltered(const String& url, JsonDocument& outDoc, const JsonDocument* filterDoc, String* errBodyOut = nullptr);
int  streamCheckAchievements(const String& url, AchCounterStream& counter, String& errBodyOut);

// ======================== DEFAULT CONFIG =========================
void setDefaultConfig() {
  cfg.wifiSsid          = "";
  cfg.wifiPass          = "";
  cfg.apiKey            = "";
  cfg.steamId           = "";
  cfg.screenIntervalSec = 8;
  cfg.screenCount       = 6;
  cfg.scanPlayedOnly    = true;
  cfg.extraAppIds       = "";

  const char* defaultNames[MAX_SCREENS] = {
    "Steam", "Games", "Time", "Achievements", "Social",
    "Most Played Games", "Screen 7", "Screen 8", "Screen 9", "Screen 10"
  };
  for (int i = 0; i < MAX_SCREENS; i++) cfg.screenNames[i] = defaultNames[i];

  // {enabled, screen, placement, size(0=Default,1=Big)}
  cfg.metrics[M_USERNAME]        = {true, 1, 1, 0};
  cfg.metrics[M_STEAM_LEVEL]     = {true, 1, 2, 1};
  cfg.metrics[M_TOTAL_GAMES]     = {true, 2, 1, 0};
  cfg.metrics[M_PLAYED_GAMES]    = {true, 2, 2, 0};
  cfg.metrics[M_GAME_BACKLOG]    = {true, 2, 3, 0};
  cfg.metrics[M_PLAYTIME]        = {true, 3, 1, 0};
  cfg.metrics[M_AVG_PLAYTIME]    = {true, 3, 2, 0};
  cfg.metrics[M_COMPLETED_GAMES] = {true, 4, 1, 0};
  cfg.metrics[M_BADGES]          = {true, 4, 2, 0};
  cfg.metrics[M_XP]              = {true, 4, 3, 0};
  cfg.metrics[M_FRIENDS]         = {true, 5, 1, 0};
  cfg.metrics[M_FRIENDS_ONLINE]  = {true, 5, 2, 0};
  cfg.metrics[M_MOST_PLAYED]     = {true, 6, 1, 0};
}

// ======================== CONFIG PERSISTENCE =====================
bool loadConfig() {
  setDefaultConfig();
  if (!littleFsOk || !LittleFS.exists(CONFIG_PATH)) {
    Serial.println("[CFG] No /config.json found, using defaults.");
    return false;
  }

  File f = LittleFS.open(CONFIG_PATH, "r");
  if (!f) return false;

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) {
    Serial.printf("[CFG] JSON parse error: %s\n", err.c_str());
    return false;
  }

  cfg.wifiSsid          = doc["wifiSsid"] | "";
  cfg.wifiPass          = doc["wifiPass"] | "";
  cfg.apiKey            = doc["apiKey"]   | "";
  cfg.steamId           = doc["steamId"]  | "";
  cfg.screenIntervalSec = constrain((int)(doc["screenInterval"] | 8), 5, 3600);
  cfg.screenCount       = constrain((int)(doc["screenCount"] | 6), 1, MAX_SCREENS);
  int cfgVer            = doc["cfgVer"] | 1;
  cfg.scanPlayedOnly    = (cfgVer < 2) ? true : (doc["scanPlayedOnly"] | true);
  cfg.extraAppIds       = doc["extraAppIds"]    | "";

  if (doc["screenNames"].is<JsonArray>()) {
    JsonArray arr = doc["screenNames"].as<JsonArray>();
    int i = 0;
    for (JsonVariant v : arr) {
      if (i >= MAX_SCREENS) break;
      String s = v.as<String>();
      if (s.length() > 0) cfg.screenNames[i] = s;
      i++;
    }
  }

  if (doc["metrics"].is<JsonObject>()) {
    JsonObject mObj = doc["metrics"].as<JsonObject>();
    for (int i = 0; i < NUM_METRICS; i++) {
      if (mObj[METRIC_KEYS[i]].is<JsonObject>()) {
        JsonObject m = mObj[METRIC_KEYS[i]].as<JsonObject>();
        cfg.metrics[i].enabled   = m["enabled"]   | cfg.metrics[i].enabled;
        cfg.metrics[i].screen    = constrain((int)(m["screen"] | cfg.metrics[i].screen), 1, MAX_SCREENS);
        cfg.metrics[i].placement = constrain((int)(m["placement"] | cfg.metrics[i].placement), 1, 4);
        cfg.metrics[i].size      = constrain((int)(m["size"] | cfg.metrics[i].size), 0, 1);
      }
    }
  }

  Serial.println("[CFG] Loaded /config.json.");
  if (cfgVer < 2) {
    saveConfig(); // persist one-time default upgrade (scanPlayedOnly=true)
  }
  return true;
}

bool saveConfig() {
  if (!littleFsOk) return false;

  JsonDocument doc;
  doc["cfgVer"]         = 2;
  doc["wifiSsid"]       = cfg.wifiSsid;
  doc["wifiPass"]       = cfg.wifiPass;
  doc["apiKey"]         = cfg.apiKey;
  doc["steamId"]        = cfg.steamId;
  doc["screenInterval"] = cfg.screenIntervalSec;
  doc["screenCount"]    = cfg.screenCount;
  doc["scanPlayedOnly"] = cfg.scanPlayedOnly;
  doc["extraAppIds"]    = cfg.extraAppIds;

  JsonArray names = doc["screenNames"].to<JsonArray>();
  for (int i = 0; i < MAX_SCREENS; i++) names.add(cfg.screenNames[i]);

  JsonObject mObj = doc["metrics"].to<JsonObject>();
  for (int i = 0; i < NUM_METRICS; i++) {
    JsonObject m = mObj[METRIC_KEYS[i]].to<JsonObject>();
    m["enabled"]   = cfg.metrics[i].enabled;
    m["screen"]    = cfg.metrics[i].screen;
    m["placement"] = cfg.metrics[i].placement;
    m["size"]      = cfg.metrics[i].size;
  }

  File f = LittleFS.open(CONFIG_PATH, "w");
  if (!f) {
    Serial.println("[CFG] Failed to open /config.json for write.");
    return false;
  }
  size_t written = serializeJson(doc, f);
  f.close();
  Serial.printf("[CFG] Saved /config.json (%u bytes).\n", (unsigned)written);
  return written > 0;
}

// ======================== LITTLEFS ACHIEVEMENT CACHE =============
void loadCacheIntoGamesList() {
  if (!littleFsOk || !LittleFS.exists(CACHE_PATH) || gamesList.empty()) return;

  File f = LittleFS.open(CACHE_PATH, "r");
  if (!f) return;

  CacheHeader hdr;
  if (f.read((uint8_t*)&hdr, sizeof(hdr)) != sizeof(hdr) ||
      hdr.magic != CACHE_MAGIC || hdr.version != CACHE_VERSION) {
    Serial.println("[CACHE] Invalid header, starting fresh.");
    f.close();
    return;
  }

  // Sort gamesList by appid temporarily for O(log N) binary-search restore
  std::sort(gamesList.begin(), gamesList.end(), [](const GameEntry& a, const GameEntry& b) {
    return a.appid < b.appid;
  });

  uint32_t matched = 0;
  uint32_t rescanned = 0;
  for (uint32_t i = 0; i < hdr.count; i++) {
    CacheRecord rec;
    if (f.read((uint8_t*)&rec, sizeof(rec)) != sizeof(rec)) break;

    auto it = std::lower_bound(gamesList.begin(), gamesList.end(), rec.appid,
      [](const GameEntry& g, uint32_t id) { return g.appid < id; });

    if (it != gamesList.end() && it->appid == rec.appid) {
      it->checked     = (rec.checked != 0);
      it->completed   = (rec.completed != 0);
      it->lastMinutes = rec.lastMinutes;
      // Playtime-triggered rescan: if user played more since last check, re-queue
      if (it->playtime > it->lastMinutes) {
        it->checked = false;
        rescanned++;
      }
      matched++;
    }
  }
  f.close();
  Serial.printf("[CACHE] Restored %u / %u cached games (%u queued for playtime rescan).\n",
                matched, hdr.count, rescanned);
}

void saveGamesListToCache() {
  if (!littleFsOk || gamesList.empty()) return;

  // Save ALL checked games (unlimited — no 200-game cap!)
  uint32_t saveCount = 0;
  for (const auto& g : gamesList) {
    if (g.checked) saveCount++;
  }

  File f = LittleFS.open(CACHE_PATH, "w");
  if (!f) {
    Serial.println("[CACHE] Failed to open /ach_cache.bin for write.");
    return;
  }

  CacheHeader hdr;
  hdr.magic    = CACHE_MAGIC;
  hdr.version  = CACHE_VERSION;
  hdr.reserved = 0;
  hdr.count    = saveCount;
  f.write((uint8_t*)&hdr, sizeof(hdr));

  for (const auto& g : gamesList) {
    if (!g.checked) continue;
    CacheRecord rec;
    rec.appid       = g.appid;
    rec.lastMinutes = g.lastMinutes;
    rec.checked     = g.checked ? 1 : 0;
    rec.completed   = g.completed ? 1 : 0;
    rec.reserved    = 0;
    f.write((uint8_t*)&rec, sizeof(rec));
  }
  f.close();
  Serial.printf("[CACHE] Saved %u checked games to %s.\n", saveCount, CACHE_PATH);
}

bool isGameEligibleForScan(const GameEntry& g) {
  if (cfg.scanPlayedOnly) {
    // Scan ALL played games even if Steam omitted has_community_visible_stats
    return g.playtime > 0;
  }
  return g.hasStats || g.playtime > 0;
}

void recalcAchievementCounters() {
  int comp = 0;
  int scannable = 0;
  int checked = 0;
  for (const auto& g : gamesList) {
    if (g.completed) comp++;
    if (isGameEligibleForScan(g)) {
      scannable++;
      if (g.checked) checked++;
    }
  }
  statCompleted        = comp;
  statScannableTotal   = scannable;
  statScannableChecked = checked;
}

// ======================== HTTP HELPERS ===========================
int httpsGetFiltered(const String& url, JsonDocument& outDoc, const JsonDocument* filterDoc, String* errBodyOut) {
  if (WiFi.status() != WL_CONNECTED) return -1;

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setTimeout(15000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  if (!http.begin(client, url)) return -2;
  http.addHeader("Accept", "application/json");
  http.addHeader("Accept-Encoding", "identity");
  http.addHeader("Connection", "close");

  int code = http.GET();
  if (code == HTTP_CODE_OK) {
    // Use getString() so chunked transfer-encoding from Steam API is properly decoded
    String payload = http.getString();
    http.end();

    DeserializationError err;
    if (filterDoc != nullptr) {
      err = deserializeJson(outDoc, payload, DeserializationOption::Filter(*filterDoc));
    } else {
      err = deserializeJson(outDoc, payload);
    }
    if (err) {
      Serial.printf("[HTTP] JSON parse error (%s) for %s\n", err.c_str(), url.c_str());
      return -3;
    }
    return HTTP_CODE_OK;
  }

  if (errBodyOut != nullptr && code > 0) {
    *errBodyOut = http.getString();
  }
  http.end();
  return code;
}

bool downloadToLittleFS(const String& url, const char* path, String& errOut) {
  if (WiFi.status() != WL_CONNECTED) {
    errOut = "WiFi not connected";
    return false;
  }

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setTimeout(25000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  if (!http.begin(client, url)) {
    errOut = "HTTP begin failed";
    return false;
  }
  http.addHeader("Accept", "application/json");
  http.addHeader("Accept-Encoding", "identity");
  http.addHeader("Connection", "close");

  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    errOut = "HTTP " + String(code);
    http.end();
    return false;
  }

  File f = LittleFS.open(path, "w");
  if (!f) {
    errOut = "Cannot open file for write";
    http.end();
    return false;
  }

  int written = http.writeToStream(&f);
  f.close();
  http.end();

  if (written <= 0) {
    errOut = "writeToStream failed (" + String(written) + ")";
    LittleFS.remove(path);
    return false;
  }

  // Quick sanity check that file starts with '{'
  File check = LittleFS.open(path, "r");
  if (!check) {
    errOut = "Reopen failed";
    return false;
  }
  int firstChar = -1;
  while (check.available()) {
    int c = check.read();
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
      firstChar = c;
      break;
    }
  }
  size_t fsize = check.size();
  check.close();

  if (firstChar != '{') {
    errOut = "Response is not JSON";
    LittleFS.remove(path);
    return false;
  }

  Serial.printf("[OG] Downloaded %s (%u bytes).\n", path, (unsigned)fsize);
  return true;
}

// ======================== STEAM API FETCHERS =====================
bool hasValidCredentials() {
  return cfg.apiKey.length() >= 16 && cfg.steamId.length() >= 10;
}

void fetchUsername() {
  String url = "https://api.steampowered.com/ISteamUser/GetPlayerSummaries/v2/?key="
               + cfg.apiKey + "&steamids=" + cfg.steamId;
  JsonDocument filter, doc;
  filter["response"]["players"][0]["personaname"] = true;
  if (httpsGetFiltered(url, doc, &filter) == HTTP_CODE_OK) {
    const char* name = doc["response"]["players"][0]["personaname"];
    if (name && strlen(name) > 0) statUsername = String(name);
  }
}

void fetchSteamLevel() {
  String url = "https://api.steampowered.com/IPlayerService/GetSteamLevel/v1/?key="
               + cfg.apiKey + "&steamid=" + cfg.steamId;
  JsonDocument doc;
  if (httpsGetFiltered(url, doc, nullptr) == HTTP_CODE_OK) {
    statSteamLevel = doc["response"]["player_level"] | 0;
  }
}

void fetchBadges() {
  String url = "https://api.steampowered.com/IPlayerService/GetBadges/v1/?key="
               + cfg.apiKey + "&steamid=" + cfg.steamId;
  JsonDocument filter, doc;
  filter["response"]["player_xp"] = true;
  filter["response"]["badges"][0]["badgeid"] = true;
  if (httpsGetFiltered(url, doc, &filter) == HTTP_CODE_OK) {
    statXP = doc["response"]["player_xp"] | 0;
    if (doc["response"]["badges"].is<JsonArray>()) {
      statBadges = doc["response"]["badges"].as<JsonArray>().size();
    }
  }
}

void fetchFriends() {
  String url = "https://api.steampowered.com/ISteamUser/GetFriendList/v1/?key="
               + cfg.apiKey + "&steamid=" + cfg.steamId + "&relationship=friend";
  JsonDocument filter, doc;
  filter["friendslist"]["friends"][0]["steamid"] = true;
  if (httpsGetFiltered(url, doc, &filter) != HTTP_CODE_OK) return;
  if (!doc["friendslist"]["friends"].is<JsonArray>()) return;

  JsonArray friends = doc["friendslist"]["friends"].as<JsonArray>();
  statFriends = friends.size();

  int onlineCount = 0;
  String batch = "";
  int inBatch = 0;

  auto flushBatch = [&]() {
    if (inBatch == 0) return;
    String sumUrl = "https://api.steampowered.com/ISteamUser/GetPlayerSummaries/v2/?key="
                    + cfg.apiKey + "&steamids=" + batch;
    JsonDocument sFilter, sDoc;
    sFilter["response"]["players"][0]["personastate"] = true;
    if (httpsGetFiltered(sumUrl, sDoc, &sFilter) == HTTP_CODE_OK) {
      if (sDoc["response"]["players"].is<JsonArray>()) {
        for (JsonObject p : sDoc["response"]["players"].as<JsonArray>()) {
          if ((p["personastate"] | 0) > 0) onlineCount++;
        }
      }
    }
    batch = "";
    inBatch = 0;
    serviceBackground();
  };

  for (JsonObject fr : friends) {
    const char* fid = fr["steamid"];
    if (!fid) continue;
    if (inBatch > 0) batch += ",";
    batch += fid;
    inBatch++;
    if (inBatch >= 100) flushBatch();
  }
  flushBatch();

  statFriendsOnline = onlineCount;
}

bool fetchOwnedGames() {
  if (!littleFsOk) {
    lastErrorMsg = "LittleFS unavailable";
    ownedGamesOk = false;
    return false;
  }

  String url = "https://api.steampowered.com/IPlayerService/GetOwnedGames/v1/?key="
               + cfg.apiKey + "&steamid=" + cfg.steamId
               + "&include_appinfo=true&include_played_free_games=true&include_free_sub=true&skip_unvetted_apps=false";

  String dlErr;
  if (!downloadToLittleFS(url, OG_PATH, dlErr)) {
    lastErrorMsg = "OwnedGames: " + dlErr;
    Serial.println("[OG] Download failed: " + dlErr);
    ownedGamesOk = false;
    return false;
  }

  File f = LittleFS.open(OG_PATH, "r");
  if (!f) {
    lastErrorMsg = "Cannot reopen /og.json";
    ownedGamesOk = false;
    return false;
  }

  // Stream-parse each game object one by one (< 2 KB RAM regardless of library size!)
  gamesList.clear();
  for (int i = 0; i < 4; i++) topGames[i] = {0, "--", 0};

  int total = 0;
  int played = 0;
  uint64_t totalMins = 0;

  if (f.find("\"games\"") && f.find("[")) {
    JsonDocument itemFilter;
    itemFilter["appid"]                       = true;
    itemFilter["name"]                        = true;
    itemFilter["playtime_forever"]            = true;
    itemFilter["has_community_visible_stats"] = true;

    while (f.available()) {
      int c;
      while ((c = f.peek()) != -1 && (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',')) {
        f.read();
      }
      c = f.peek();
      if (c == ']' || c == -1) break;

      JsonDocument item;
      DeserializationError err = deserializeJson(item, f, DeserializationOption::Filter(itemFilter));
      if (err) {
        Serial.printf("[OG] Element parse error at game #%d: %s\n", total, err.c_str());
        break;
      }

      uint32_t appid   = item["appid"] | 0UL;
      uint32_t mins    = item["playtime_forever"] | 0UL;
      bool     hasStat = item["has_community_visible_stats"] | false;
      const char* gName = item["name"] | "";

      if (appid == 0) continue;

      total++;
      if (mins > 0) {
        played++;
        totalMins += mins;

        // Maintain top 4 most played games
        for (int t = 0; t < 4; t++) {
          if (mins > topGames[t].minutes) {
            for (int k = 3; k > t; k--) topGames[k] = topGames[k - 1];
            topGames[t].appid   = appid;
            topGames[t].minutes = mins;
            topGames[t].name    = (gName && strlen(gName) > 0) ? String(gName) : ("App " + String(appid));
            break;
          }
        }
      }

      GameEntry ge;
      ge.appid       = appid;
      ge.playtime    = mins;
      ge.lastMinutes = 0;
      ge.hasStats    = hasStat;
      ge.checked     = false;
      ge.completed   = false;
      gamesList.push_back(ge);

      if ((total % 50) == 0) serviceBackground();
    }
  }
  f.close();

  statTotalGames   = total;
  statPlayedGames  = played;
  statBacklog      = max(0, total - played);
  statTotalMinutes = totalMins;
  statAvgHours     = (played > 0) ? ((float)totalMins / 60.0f / (float)played) : 0.0f;

  // Append any user-specified Extra AppIDs (e.g. Steam Family Sharing games not in GetOwnedGames)
  if (cfg.extraAppIds.length() > 0) {
    String raw = cfg.extraAppIds;
    int pos = 0;
    while (pos < (int)raw.length()) {
      while (pos < (int)raw.length() && !isDigit(raw[pos])) pos++;
      int start = pos;
      while (pos < (int)raw.length() && isDigit(raw[pos])) pos++;
      if (pos > start) {
        uint32_t extraId = (uint32_t)raw.substring(start, pos).toInt();
        if (extraId > 0) {
          bool exists = false;
          for (const auto& g : gamesList) {
            if (g.appid == extraId) { exists = true; break; }
          }
          if (!exists) {
            GameEntry ge;
            ge.appid       = extraId;
            ge.playtime    = 1; // prioritize scanning
            ge.lastMinutes = 0;
            ge.hasStats    = true;
            ge.checked     = false;
            ge.completed   = false;
            gamesList.push_back(ge);
          }
        }
      }
    }
  }

  // Restore ALL cached achievement results from LittleFS (unlimited games!)
  loadCacheIntoGamesList();
  recalcAchievementCounters();

  ownedGamesOk = true;
  lastErrorMsg = "";
  Serial.printf("[OG] Parsed %d games (%d played, %d scannable, %d already cached, %d completed). FreeHeap=%u\n",
                statTotalGames, statPlayedGames, statScannableTotal, statScannableChecked,
                statCompleted, (unsigned)ESP.getFreeHeap());
  return true;
}

// Zero-RAM streaming counter for ISteamUserStats/GetPlayerAchievements/v1
// Handles games with 1 to 10,000+ achievements without buffering the JSON in RAM.
class AchCounterStream : public Stream {
public:
  int    unlocked       = 0;
  int    locked         = 0;
  bool   sawSuccessTrue = false;
  bool   sawSuccessFalse = false;
  size_t totalBytes     = 0;
  String headSnippet;
  String gameName;

  int available() override { return 0; }
  int read() override      { return -1; }
  int peek() override      { return -1; }
  void flush() override    {}

  size_t write(uint8_t b) override {
    return write(&b, 1);
  }

  size_t write(const uint8_t* buffer, size_t size) override {
    totalBytes += size;
    for (size_t i = 0; i < size; i++) {
      char c = (char)buffer[i];
      if (headSnippet.length() < 140) {
        headSnippet += (c == '\r' || c == '\n') ? ' ' : c;
      }

      // Append to compact sliding window (skip spaces after ':' to simplify matching)
      win += c;
      if (win.length() > 96) {
        win.remove(0, win.length() - 64);
      }

      // Extract "gameName":"..." once if present
      if (gameName.length() == 0 && c == '"') {
        int gnPos = win.indexOf("\"gameName\":\"");
        if (gnPos >= 0) {
          int valStart = gnPos + 12;
          if ((int)win.length() - 1 > valStart) {
            gameName = win.substring(valStart, win.length() - 1);
          }
        }
      }

      // Match "achieved":1 / "achieved": 1 / "achieved":0 / "achieved": 0
      if (c == '1' || c == '0') {
        if (endsWithKeyDigit("\"achieved\":", c)) {
          if (c == '1') unlocked++;
          else locked++;
        }
      } else if (c == 'e') {
        if (endsWithKeyWord("\"success\":", "true")) sawSuccessTrue = true;
        else if (endsWithKeyWord("\"success\":", "false")) sawSuccessFalse = true;
      }
    }
    return size;
  }

private:
  String win;

  bool endsWithKeyDigit(const char* key, char digit) const {
    int n = win.length();
    if (n < 2 || win[n - 1] != digit) return false;
    int p = n - 2;
    while (p >= 0 && (win[p] == ' ' || win[p] == '\t')) p--;
    int klen = strlen(key);
    if (p + 1 < klen) return false;
    return win.substring(p + 1 - klen, p + 1) == key;
  }

  bool endsWithKeyWord(const char* key, const char* word) const {
    int wlen = strlen(word);
    int n = win.length();
    if (n < wlen) return false;
    if (win.substring(n - wlen) != word) return false;
    int p = n - wlen - 1;
    while (p >= 0 && (win[p] == ' ' || win[p] == '\t')) p--;
    int klen = strlen(key);
    if (p + 1 < klen) return false;
    return win.substring(p + 1 - klen, p + 1) == key;
  }
};

int streamCheckAchievements(const String& url, AchCounterStream& counter, String& errBodyOut) {
  if (WiFi.status() != WL_CONNECTED) return -1;

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setTimeout(20000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  if (!http.begin(client, url)) return -2;
  http.addHeader("Accept", "application/json");
  http.addHeader("Accept-Encoding", "identity");
  http.addHeader("Connection", "close");

  int code = http.GET();
  if (code == HTTP_CODE_OK) {
    int written = http.writeToStream(&counter);
    http.end();
    if (written <= 0 && counter.totalBytes == 0) {
      return -3;
    }
    return HTTP_CODE_OK;
  }

  if (code > 0) {
    errBodyOut = http.getString();
  }
  http.end();
  return code;
}

void updateAchievementsBatch(int maxChecks) {
  if (gamesList.empty() || WiFi.status() != WL_CONNECTED) return;

  // Build list of indices needing a check, prioritizing highest playtime first
  // so played/completed games are discovered first!
  std::vector<size_t> queue;
  queue.reserve(gamesList.size());
  for (size_t i = 0; i < gamesList.size(); i++) {
    const auto& g = gamesList[i];
    if (g.checked) continue;
    if (!isGameEligibleForScan(g)) continue;
    queue.push_back(i);
  }

  if (queue.empty()) {
    recalcAchievementCounters();
    return;
  }

  std::sort(queue.begin(), queue.end(), [](size_t a, size_t b) {
    return gamesList[a].playtime > gamesList[b].playtime;
  });

  int checkedThisCycle = 0;
  int okCount = 0;
  int consecutive403 = 0;
  std::vector<size_t> forbiddenIndices;
  String last403Detail = "";
  bool anyUpdated = false;

  for (size_t idx : queue) {
    if (checkedThisCycle >= maxChecks) break;
    if (WiFi.status() != WL_CONNECTED) break;

    GameEntry& g = gamesList[idx];
    String url = "https://api.steampowered.com/ISteamUserStats/GetPlayerAchievements/v1/?appid="
                 + String(g.appid) + "&key=" + cfg.apiKey + "&steamid=" + cfg.steamId;

    AchCounterStream counter;
    String errBody;
    int code = streamCheckAchievements(url, counter, errBody);

    if (code == HTTP_CODE_OK) {
      consecutive403 = 0;
      okCount++;
      int totalAch = counter.unlocked + counter.locked;

      if (counter.sawSuccessTrue || totalAch > 0) {
        g.completed   = (totalAch > 0 && counter.locked == 0);
        g.checked     = true;
        g.lastMinutes = g.playtime;
        anyUpdated    = true;
        if (counter.gameName.length() > 0 && g.completed) {
          extraAppNames[g.appid] = counter.gameName;
        }
        if (g.completed) {
          Serial.printf("[ACH] 100%% COMPLETED: appid=%u (%s) %d/%d (%u bytes)\n",
                        g.appid, counter.gameName.c_str(), counter.unlocked, totalAch, (unsigned)counter.totalBytes);
        }
      } else if (counter.sawSuccessFalse) {
        Serial.printf("[ACH] HTTP 200 success=false appid=%u: %s\n", g.appid, counter.headSnippet.c_str());
        if (counter.headSnippet.indexOf("no stats") >= 0 || counter.headSnippet.indexOf("not have stats") >= 0) {
          g.completed   = false;
          g.checked     = true;
          g.lastMinutes = g.playtime;
          anyUpdated    = true;
        }
      } else {
        Serial.printf("[ACH] HTTP 200 unexpected payload appid=%u (%u bytes): %s\n",
                      g.appid, (unsigned)counter.totalBytes, counter.headSnippet.c_str());
      }
      checkedThisCycle++;
    } else if (code == 400) {
      consecutive403 = 0;
      okCount++;
      errBody.replace("\r", " ");
      errBody.replace("\n", " ");
      Serial.printf("[ACH] HTTP 400 appid=%u: %s\n", g.appid, errBody.c_str());
      // Steam returns HTTP 400 for apps without stats/achievements
      g.completed   = false;
      g.checked     = true;
      g.lastMinutes = g.playtime;
      anyUpdated    = true;
      checkedThisCycle++;
    } else if (code == 429) {
      Serial.println("[ACH] Rate limited (HTTP 429), pausing batch until next cycle.");
      lastErrorMsg = "Steam API rate limited (429), retrying next cycle";
      break;
    } else if (code == 403) {
      consecutive403++;
      forbiddenIndices.push_back(idx);
      errBody.replace("\r", " ");
      errBody.replace("\n", " ");
      errBody.trim();
      String snippet = errBody.substring(0, min((int)errBody.length(), 90));
      last403Detail = "HTTP 403 (appid " + String(g.appid) + "): " + snippet;
      Serial.printf("[ACH] %s\n", last403Detail.c_str());
      checkedThisCycle++;

      if (okCount == 0 && consecutive403 >= 5) {
        Serial.println("[ACH] 5 consecutive HTTP 403 errors with 0 successes — stopping batch.");
        lastErrorMsg = last403Detail;
        break;
      }
    } else if (code == 500 && errBody.indexOf("Internal server error") >= 0) {
      // Some delisted or broken Steam apps permanently return HTTP 500
      errBody.replace("\r", " ");
      errBody.replace("\n", " ");
      Serial.printf("[ACH] HTTP 500 (skipping broken app) appid=%u: %s\n", g.appid, errBody.c_str());
      g.completed   = false;
      g.checked     = true;
      g.lastMinutes = g.playtime;
      anyUpdated    = true;
      checkedThisCycle++;
    } else {
      Serial.printf("[ACH] Error (%d) for appid=%u: %s\n", code, g.appid, errBody.c_str());
      checkedThisCycle++;
    }

    recalcAchievementCounters();
    serviceBackground();
    delay(ACH_DELAY_MS);
  }

  // If other games succeeded (in this batch or already cached), any 403s were per-game restrictions
  // -> cache as checked so the final 1-2 restricted games don't stay stuck forever.
  if ((okCount > 0 || statScannableChecked > 0) && !forbiddenIndices.empty()) {
    for (size_t fIdx : forbiddenIndices) {
      gamesList[fIdx].completed   = false;
      gamesList[fIdx].checked     = true;
      gamesList[fIdx].lastMinutes = gamesList[fIdx].playtime;
    }
    anyUpdated = true;
    recalcAchievementCounters();
    Serial.printf("[ACH] Marked %u per-game HTTP 403 app(s) as skipped.\n", (unsigned)forbiddenIndices.size());
  }

  if (anyUpdated) {
    saveGamesListToCache();
  }
  Serial.printf("[ACH] Batch done: %d checked (%d ok, %u skipped-403) | Progress %d/%d | Completed=%d\n",
                checkedThisCycle, okCount, (unsigned)forbiddenIndices.size(),
                statScannableChecked, statScannableTotal, statCompleted);
}

void runFullFetchCycle() {
  if (isFetching) return;
  if (WiFi.status() != WL_CONNECTED || !hasValidCredentials()) return;

  isFetching = true;
  Serial.printf("\n=== Fetch Cycle Start | FreeHeap=%u ===\n", (unsigned)ESP.getFreeHeap());

  fetchUsername();
  serviceBackground();

  fetchSteamLevel();
  serviceBackground();

  bool ogOk = fetchOwnedGames();
  serviceBackground();

  fetchBadges();
  serviceBackground();

  fetchFriends();
  serviceBackground();

  if (ogOk) {
    updateAchievementsBatch(ACH_BATCH_SIZE);
  }

  drawCurrentScreen();
  Serial.printf("=== Fetch Cycle End | FreeHeap=%u ===\n", (unsigned)ESP.getFreeHeap());
  isFetching = false;
}

// Resolve names for completed appids directly from /og.json (for Web UI display)
void appendCompletedGameNamesJson(JsonArray& outArr) {
  std::vector<uint32_t> compIds;
  for (const auto& g : gamesList) {
    if (g.completed) compIds.push_back(g.appid);
  }
  if (compIds.empty()) return;

  std::sort(compIds.begin(), compIds.end());

  if (!isFetching && littleFsOk && LittleFS.exists(OG_PATH)) {
    File f = LittleFS.open(OG_PATH, "r");
    if (f && f.find("\"games\"") && f.find("[")) {
      JsonDocument itemFilter;
      itemFilter["appid"] = true;
      itemFilter["name"]  = true;

      while (f.available() && !compIds.empty()) {
        int c;
        while ((c = f.peek()) != -1 && (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',')) {
          f.read();
        }
        c = f.peek();
        if (c == ']' || c == -1) break;

        JsonDocument item;
        if (deserializeJson(item, f, DeserializationOption::Filter(itemFilter))) break;

        uint32_t id = item["appid"] | 0UL;
        auto it = std::lower_bound(compIds.begin(), compIds.end(), id);
        if (it != compIds.end() && *it == id) {
          const char* nm = item["name"] | "";
          outArr.add((nm && strlen(nm) > 0) ? String(nm) : ("App " + String(id)));
          compIds.erase(it);
        }
      }
      f.close();
    }
  }

  // Fallback for any IDs not found in /og.json (e.g. Steam Family extra AppIDs)
  for (uint32_t id : compIds) {
    auto it = extraAppNames.find(id);
    if (it != extraAppNames.end() && it->second.length() > 0) {
      outArr.add(it->second);
    } else {
      outArr.add("App " + String(id));
    }
  }
}

// ======================== OLED RENDERING =========================
String trimTextToWidth(const String& text, uint8_t textSize, int maxWidthPx) {
  int charW = 6 * textSize;
  int maxChars = maxWidthPx / charW;
  if (maxChars < 1) return "";
  if ((int)text.length() <= maxChars) return text;
  if (maxChars <= 2) return text.substring(0, maxChars);
  return text.substring(0, maxChars - 2) + "..";
}

String formatMetricLine(int metricIdx, bool& isBigAllowed) {
  isBigAllowed = true;
  switch (metricIdx) {
    case M_USERNAME:        return "User: " + statUsername;
    case M_STEAM_LEVEL:     return "Level: " + String(statSteamLevel);
    case M_TOTAL_GAMES:     return "Games: " + String(statTotalGames);
    case M_PLAYED_GAMES:    return "Played: " + String(statPlayedGames);
    case M_GAME_BACKLOG:    return "Backlog: " + String(statBacklog);
    case M_PLAYTIME:        return "Playtime: " + String((unsigned long)(statTotalMinutes / 60ULL)) + "h";
    case M_AVG_PLAYTIME:    return "Avg: " + String(statAvgHours, 1) + "h";
    case M_COMPLETED_GAMES: return "Completed: " + String(statCompleted);
    case M_BADGES:          return "Badges: " + String(statBadges);
    case M_XP:              return "XP: " + String(statXP);
    case M_FRIENDS:         return "Friends: " + String(statFriends);
    case M_FRIENDS_ONLINE:  return "Online: " + String(statFriendsOnline);
    default:
      isBigAllowed = false;
      return "";
  }
}

String formatMetricBigValue(int metricIdx) {
  switch (metricIdx) {
    case M_USERNAME:        return statUsername;
    case M_STEAM_LEVEL:     return "LVL " + String(statSteamLevel);
    case M_TOTAL_GAMES:     return String(statTotalGames);
    case M_PLAYED_GAMES:    return String(statPlayedGames);
    case M_GAME_BACKLOG:    return String(statBacklog);
    case M_PLAYTIME:        return String((unsigned long)(statTotalMinutes / 60ULL)) + "h";
    case M_AVG_PLAYTIME:    return String(statAvgHours, 1) + "h";
    case M_COMPLETED_GAMES: return String(statCompleted);
    case M_BADGES:          return String(statBadges);
    case M_XP:              return String(statXP);
    case M_FRIENDS:         return String(statFriends);
    case M_FRIENDS_ONLINE:  return String(statFriendsOnline);
    default:                return "";
  }
}

void drawStatusSplash(const String& line1, const String& line2 = "", const String& line3 = "", const String& line4 = "") {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextWrap(false);
  display.setTextSize(1);
  display.setCursor(0, 4);  display.print(trimTextToWidth(line1, 1, SCREEN_WIDTH));
  display.setCursor(0, 20); display.print(trimTextToWidth(line2, 1, SCREEN_WIDTH));
  display.setCursor(0, 36); display.print(trimTextToWidth(line3, 1, SCREEN_WIDTH));
  display.setCursor(0, 52); display.print(trimTextToWidth(line4, 1, SCREEN_WIDTH));
  display.display();
}

void drawCurrentScreen() {
  if (apModeActive) return;

  uint8_t scrCount = constrain(cfg.screenCount, (uint8_t)1, (uint8_t)MAX_SCREENS);
  if (currentScreenIdx >= scrCount) currentScreenIdx = 0;
  uint8_t activeScreen = currentScreenIdx + 1; // 1..10

  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextWrap(false);

  // Header title
  display.setTextSize(1);
  String title = cfg.screenNames[currentScreenIdx];
  if (title.length() == 0) title = "Screen " + String(activeScreen);

  bool wifiDown = (WiFi.status() != WL_CONNECTED);
  int maxTitleW = wifiDown ? (SCREEN_WIDTH - 34) : SCREEN_WIDTH;
  String trimmedTitle = trimTextToWidth(title, 1, maxTitleW);
  int16_t x1, y1;
  uint16_t tw, th;
  display.getTextBounds(trimmedTitle, 0, 0, &x1, &y1, &tw, &th);
  display.setCursor((maxTitleW - (int)tw) / 2, 0);
  display.print(trimmedTitle);

  if (wifiDown) {
    display.setCursor(SCREEN_WIDTH - 30, 0);
    display.print("WiFi!");
  } else if (!ownedGamesOk && hasValidCredentials()) {
    display.setCursor(SCREEN_WIDTH - 18, 0);
    display.print("OG!");
  }

  display.drawLine(0, 10, SCREEN_WIDTH - 1, 10, SSD1306_WHITE);

  if (!hasValidCredentials()) {
    display.setCursor(0, 20);
    display.print("Open Web UI to set");
    display.setCursor(0, 32);
    display.print("Steam API Key & ID:");
    display.setCursor(0, 46);
    display.print("http://" + WiFi.localIP().toString());
    display.display();
    return;
  }

  // Check if MostPlayedGames is enabled on this screen
  if (cfg.metrics[M_MOST_PLAYED].enabled && cfg.metrics[M_MOST_PLAYED].screen == activeScreen) {
    display.setTextSize(1);
    const int yPos[4] = {15, 27, 39, 51};
    for (int i = 0; i < 4; i++) {
      String hrs = String((unsigned long)(topGames[i].minutes / 60ULL)) + "h";
      String prefix = String(i + 1) + ".";
      int hrsW = hrs.length() * 6;
      int availNameW = SCREEN_WIDTH - (prefix.length() * 6) - hrsW - 4;
      String nm = trimTextToWidth(topGames[i].name, 1, max(12, availNameW));

      display.setCursor(0, yPos[i]);
      display.print(prefix);
      display.print(nm);
      display.setCursor(SCREEN_WIDTH - hrsW, yPos[i]);
      display.print(hrs);
    }
    display.display();
    return;
  }

  // Render normal metrics assigned to this screen in slot order (1..4)
  const int slotY[4] = {15, 27, 39, 51};
  for (int slot = 1; slot <= 4; slot++) {
    for (int m = 0; m < NUM_METRICS; m++) {
      if (m == M_MOST_PLAYED) continue;
      if (!cfg.metrics[m].enabled) continue;
      if (cfg.metrics[m].screen != activeScreen) continue;
      if (cfg.metrics[m].placement != slot) continue;

      if (cfg.metrics[m].size == 1) {
        // Big text (size 2 = 16px tall) centered horizontally
        display.setTextSize(2);
        String txt = trimTextToWidth(formatMetricBigValue(m), 2, SCREEN_WIDTH);
        display.getTextBounds(txt, 0, 0, &x1, &y1, &tw, &th);
        int y = min(slotY[slot - 1], SCREEN_HEIGHT - 16);
        display.setCursor((SCREEN_WIDTH - (int)tw) / 2, y);
        display.print(txt);
      } else {
        display.setTextSize(1);
        bool unused;
        String line = trimTextToWidth(formatMetricLine(m, unused), 1, SCREEN_WIDTH);
        display.setCursor(0, slotY[slot - 1]);
        display.print(line);
      }
      break; // one metric per slot
    }
  }

  display.display();
}

// ======================== WEB UI HTML ============================
static const char WIFI_HTML[] PROGMEM = R"rawliteral(
<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Steam Trophy Wi-Fi Setup</title>
<style>
body{font-family:system-ui,-apple-system,sans-serif;background:#1b2838;color:#c7d5e0;margin:0;padding:20px}
.card{max-width:420px;margin:20px auto;background:#2a475e;padding:20px;border-radius:10px;box-shadow:0 6px 20px rgba(0,0,0,.35)}
h1{margin:0 0 14px;font-size:20px;color:#fff}
label{display:block;margin:10px 0 4px;font-size:13px}
input{width:100%;box-sizing:border-box;padding:10px;border:1px solid #417a9b;border-radius:6px;background:#16202d;color:#fff}
button{margin-top:16px;width:100%;padding:11px;border:0;border-radius:6px;background:#66c0f4;color:#0b141c;font-weight:700;cursor:pointer}
.muted{margin-top:10px;font-size:12px;color:#9eb7c9}
</style></head><body>
<div class="card">
  <h1>Connect to Wi-Fi</h1>
  <form id="f">
    <label>Wi-Fi SSID</label><input id="s" required>
    <label>Password</label><input id="p" type="password">
    <button type="submit">Save &amp; Connect</button>
    <div class="muted">After connecting, the setup network shuts off and the OLED shows your local IP.</div>
  </form>
  <div id="msg" class="muted"></div>
</div>
<script>
const el=s=>document.querySelector(s);
el("#f").addEventListener("submit",async e=>{
  e.preventDefault();
  el("#msg").textContent="Saving & connecting...";
  try{
    const r=await fetch("/saveWifi",{method:"POST",headers:{"Content-Type":"application/json"},
      body:JSON.stringify({ssid:el("#s").value,pass:el("#p").value})});
    el("#msg").textContent=await r.text();
  }catch(err){el("#msg").textContent="Failed: "+err;}
});
</script></body></html>
)rawliteral";

static const char MAIN_HTML[] PROGMEM = R"rawliteral(
<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Steam Trophy Display (S3)</title>
<style>
body{font-family:system-ui,-apple-system,sans-serif;background:#1b2838;color:#c7d5e0;margin:0;padding:16px}
.wrap{max-width:920px;margin:0 auto}
.card{background:#2a475e;padding:16px;border-radius:10px;margin-bottom:16px;box-shadow:0 4px 14px rgba(0,0,0,.3)}
h1{margin:0 0 8px;font-size:22px;color:#fff;display:flex;align-items:center;gap:10px;flex-wrap:wrap}
h2{margin:0 0 12px;font-size:16px;color:#66c0f4}
.pill{background:#16202d;color:#66c0f4;padding:3px 10px;border-radius:999px;font-size:12px}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(220px,1fr));gap:12px}
label{display:block;font-size:12px;margin-bottom:4px;color:#9eb7c9}
input,select{width:100%;box-sizing:border-box;padding:8px;border:1px solid #417a9b;border-radius:6px;background:#16202d;color:#fff}
input[type=checkbox]{width:auto;transform:scale(1.2)}
table{width:100%;border-collapse:collapse;font-size:13px}
th,td{padding:7px 6px;border-bottom:1px solid rgba(255,255,255,.1);text-align:left}
th{color:#66c0f4}
.btn{padding:10px 16px;border:0;border-radius:6px;background:#66c0f4;color:#0b141c;font-weight:700;cursor:pointer;margin-right:8px;margin-top:8px}
.btn2{background:#3d6b8a;color:#fff}
.btnWarn{background:#c94a4a;color:#fff}
.statbox{background:#16202d;padding:10px 12px;border-radius:8px}
.statnum{font-size:20px;font-weight:700;color:#fff}
.statlbl{font-size:11px;color:#8fa8ba}
.barwrap{background:#16202d;border-radius:999px;height:10px;overflow:hidden;margin:8px 0}
.bar{background:#66c0f4;height:100%;width:0%;transition:width .4s}
.tags{display:flex;flex-wrap:wrap;gap:6px;margin-top:8px}
.tag{background:#16202d;border:1px solid #417a9b;padding:4px 9px;border-radius:999px;font-size:12px;color:#d6e9f7}
.muted{font-size:12px;color:#9eb7c9;margin-top:6px}
.err{color:#ff8f8f;font-weight:600}
</style></head><body>
<div class="wrap">
  <h1>Steam Trophy Display <span id="ip" class="pill">...</span> <span id="rssi" class="pill">...</span></h1>

  <div class="card">
    <h2>Live Status &amp; Achievement Scanner</h2>
    <div class="grid">
      <div class="statbox"><div class="statnum" id="stUser">--</div><div class="statlbl">Username (Level <span id="stLvl">0</span>)</div></div>
      <div class="statbox"><div class="statnum" id="stGames">0</div><div class="statlbl">Total Games (<span id="stPlayed">0</span> played)</div></div>
      <div class="statbox"><div class="statnum" id="stComp">0</div><div class="statlbl">100% Completed Games</div></div>
      <div class="statbox"><div class="statnum" id="stScan">0 / 0</div><div class="statlbl">Achievements Scanned (LittleFS Cache)</div></div>
    </div>
    <div class="barwrap"><div class="bar" id="scanBar"></div></div>
    <div id="stErr" class="muted err"></div>
    <div id="compListWrap" style="display:none;margin-top:10px">
      <div class="muted">Detected 100% Completed Games:</div>
      <div id="compTags" class="tags"></div>
    </div>
    <div style="margin-top:8px">
      <button class="btn btn2" type="button" onclick="triggerAction('/refreshNow')">Refresh Now</button>
      <button class="btn btnWarn" type="button" onclick="if(confirm('Clear achievement cache and rescan all games?')) triggerAction('/rescan')">Clear Cache &amp; Rescan</button>
    </div>
    <div id="actMsg" class="muted"></div>
  </div>

  <div class="card">
    <h2>Steam &amp; Display Settings</h2>
    <div class="grid">
      <div><label>Steam API Key</label><input id="apiKey" placeholder="Paste your Steam Web API key"></div>
      <div><label>SteamID64</label><input id="steamId" placeholder="7656119xxxxxxxxxx"></div>
      <div><label>Screen Rotation Interval (seconds, min 5)</label><input id="screenInterval" type="number" min="5" max="3600"></div>
      <div><label>Number of Screens (1-10)</label><input id="screenCount" type="number" min="1" max="10"></div>
    </div>
    <div style="margin-top:12px">
      <label>Extra AppIDs (optional, comma-separated — e.g. Steam Family Sharing games)</label>
      <input id="extraAppIds" placeholder="e.g. 1245620, 1086940">
    </div>
    <div style="margin-top:12px">
      <label style="display:flex;align-items:center;gap:8px;cursor:pointer;color:#c7d5e0">
        <input id="scanPlayedOnly" type="checkbox"> Only scan games with playtime &gt; 0 (faster initial scan)
      </label>
    </div>
    <h2 style="margin-top:16px">Screen Titles</h2>
    <div id="screenNamesGrid" class="grid"></div>
  </div>

  <div class="card">
    <h2>Metrics Layout</h2>
    <table>
      <thead><tr><th>Metric</th><th>Enabled</th><th>Screen (1-10)</th><th>Slot (1-4)</th><th>Text Size</th></tr></thead>
      <tbody id="metricsBody"></tbody>
    </table>
    <button class="btn" type="button" onclick="saveAll()">Save &amp; Reboot</button>
    <div id="saveMsg" class="muted"></div>
  </div>

  <div class="card">
    <h2>Wi-Fi Settings</h2>
    <div class="grid">
      <div><label>Wi-Fi SSID</label><input id="wifiSsid"></div>
      <div><label>Wi-Fi Password (leave blank to keep current)</label><input id="wifiPass" type="password" placeholder="••••••••"></div>
    </div>
    <button class="btn btn2" type="button" onclick="saveWifi()">Update Wi-Fi &amp; Reconnect</button>
    <div id="wifiMsg" class="muted"></div>
  </div>
</div>

<script>
const METRICS=["Username","SteamLevel","TotalGames","PlayedGames","GameBacklog","Playtime",
  "AveragePlaytime","CompletedGames","Badges","XP","Friends","FriendsOnline","MostPlayedGames"];
const el=s=>document.querySelector(s);

async function loadAll(){
  const [cfg,w] = await Promise.all([
    fetch("/getConfig").then(r=>r.json()),
    fetch("/wifi").then(r=>r.json())
  ]);
  el("#ip").textContent = w.ip || "";
  el("#rssi").textContent = (w.ssid||"") + " (" + (w.rssi||0) + " dBm)";
  el("#wifiSsid").value = w.ssid || "";

  el("#apiKey").value = cfg.apiKey || "";
  el("#steamId").value = cfg.steamId || "";
  el("#screenInterval").value = cfg.screenInterval || 8;
  el("#screenCount").value = cfg.screenCount || 6;
  el("#extraAppIds").value = cfg.extraAppIds || "";
  el("#scanPlayedOnly").checked = !!cfg.scanPlayedOnly;

  const sng = el("#screenNamesGrid");
  sng.innerHTML = "";
  for(let i=0;i<10;i++){
    const nm = (cfg.screenNames && cfg.screenNames[i]) ? cfg.screenNames[i] : ("Screen "+(i+1));
    sng.innerHTML += `<div><label>Screen ${i+1}</label><input id="sn_${i}" value="${nm.replace(/"/g,'&quot;')}"></div>`;
  }

  const tb = el("#metricsBody");
  tb.innerHTML = "";
  for(const k of METRICS){
    const m = (cfg.metrics && cfg.metrics[k]) || {enabled:false,screen:1,placement:1,size:0};
    tb.innerHTML += `<tr>
      <td>${k}</td>
      <td><input type="checkbox" id="en_${k}" ${m.enabled?"checked":""}></td>
      <td><input type="number" min="1" max="10" id="sc_${k}" value="${m.screen}"></td>
      <td><input type="number" min="1" max="4" id="pl_${k}" value="${m.placement}"></td>
      <td><select id="sz_${k}"><option value="0" ${m.size==0?"selected":""}>Default</option><option value="1" ${m.size==1?"selected":""}>Big</option></select></td>
    </tr>`;
  }
  loadStatus();
}

async function loadStatus(){
  try{
    const s = await fetch("/status").then(r=>r.json());
    el("#stUser").textContent = s.username || "--";
    el("#stLvl").textContent = s.steamLevel || 0;
    el("#stGames").textContent = s.totalGames || 0;
    el("#stPlayed").textContent = s.playedGames || 0;
    el("#stComp").textContent = s.completedGames || 0;
    el("#stScan").textContent = `${s.scannableChecked||0} / ${s.scannableTotal||0}` + (s.isFetching?" (scanning...)":"");
    const pct = s.scannableTotal > 0 ? Math.round((s.scannableChecked / s.scannableTotal)*100) : 0;
    el("#scanBar").style.width = pct + "%";
    el("#stErr").textContent = s.lastError || "";
    const tags = el("#compTags");
    if(s.completedList && s.completedList.length){
      el("#compListWrap").style.display = "block";
      tags.innerHTML = s.completedList.map(n=>`<span class="tag">${n.replace(/</g,'&lt;')}</span>`).join("");
    } else {
      el("#compListWrap").style.display = "none";
    }
  }catch(e){}
}

async function saveAll(){
  const screenNames=[];
  for(let i=0;i<10;i++) screenNames.push(el("#sn_"+i).value);
  const metrics={};
  for(const k of METRICS){
    metrics[k]={
      enabled: el("#en_"+k).checked,
      screen: parseInt(el("#sc_"+k).value)||1,
      placement: parseInt(el("#pl_"+k).value)||1,
      size: parseInt(el("#sz_"+k).value)||0
    };
  }
  const body = JSON.stringify({
    apiKey: el("#apiKey").value.trim(),
    steamId: el("#steamId").value.trim(),
    screenInterval: parseInt(el("#screenInterval").value)||8,
    screenCount: parseInt(el("#screenCount").value)||6,
    extraAppIds: el("#extraAppIds").value.trim(),
    scanPlayedOnly: el("#scanPlayedOnly").checked,
    screenNames, metrics
  });
  el("#saveMsg").textContent = "Saving...";
  const r = await fetch("/saveConfig",{method:"POST",headers:{"Content-Type":"application/json"},body});
  el("#saveMsg").textContent = await r.text();
}

async function saveWifi(){
  el("#wifiMsg").textContent = "Updating Wi-Fi...";
  const r = await fetch("/saveWifi",{method:"POST",headers:{"Content-Type":"application/json"},
    body:JSON.stringify({ssid:el("#wifiSsid").value.trim(),pass:el("#wifiPass").value})});
  el("#wifiMsg").textContent = await r.text();
}

async function triggerAction(path){
  el("#actMsg").textContent = "Queued...";
  const r = await fetch(path,{method:"POST"});
  el("#actMsg").textContent = await r.text();
  setTimeout(loadStatus, 2500);
}

loadAll();
setInterval(loadStatus, 10000);
</script></body></html>
)rawliteral";

// ======================== WEB HANDLERS ===========================
void handleRoot() {
  if (apModeActive) {
    server.send_P(200, "text/html", WIFI_HTML);
  } else {
    server.send_P(200, "text/html", MAIN_HTML);
  }
}

void handleWifiUi() {
  server.send_P(200, "text/html", WIFI_HTML);
}

void handleGetConfig() {
  JsonDocument doc;
  doc["apiKey"]         = cfg.apiKey;
  doc["steamId"]        = cfg.steamId;
  doc["screenInterval"] = cfg.screenIntervalSec;
  doc["screenCount"]    = cfg.screenCount;
  doc["scanPlayedOnly"] = cfg.scanPlayedOnly;
  doc["extraAppIds"]    = cfg.extraAppIds;

  JsonArray names = doc["screenNames"].to<JsonArray>();
  for (int i = 0; i < MAX_SCREENS; i++) names.add(cfg.screenNames[i]);

  JsonObject mObj = doc["metrics"].to<JsonObject>();
  for (int i = 0; i < NUM_METRICS; i++) {
    JsonObject m = mObj[METRIC_KEYS[i]].to<JsonObject>();
    m["enabled"]   = cfg.metrics[i].enabled;
    m["screen"]    = cfg.metrics[i].screen;
    m["placement"] = cfg.metrics[i].placement;
    m["size"]      = cfg.metrics[i].size;
  }

  String out;
  serializeJson(doc, out);
  server.send(200, "application/json", out);
}

void handleWifiInfo() {
  JsonDocument doc;
  doc["ssid"] = (WiFi.status() == WL_CONNECTED) ? WiFi.SSID() : cfg.wifiSsid;
  doc["ip"]   = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
  doc["rssi"] = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0;
  String out;
  serializeJson(doc, out);
  server.send(200, "application/json", out);
}

void handleStatus() {
  JsonDocument doc;
  doc["username"]         = statUsername;
  doc["steamLevel"]       = statSteamLevel;
  doc["totalGames"]       = statTotalGames;
  doc["playedGames"]      = statPlayedGames;
  doc["completedGames"]   = statCompleted;
  doc["scannableTotal"]   = statScannableTotal;
  doc["scannableChecked"] = statScannableChecked;
  doc["isFetching"]       = isFetching;
  doc["lastError"]        = lastErrorMsg;
  doc["freeHeap"]         = ESP.getFreeHeap();

  JsonArray compArr = doc["completedList"].to<JsonArray>();
  appendCompletedGameNamesJson(compArr);

  String out;
  serializeJson(doc, out);
  server.send(200, "application/json", out);
}

void handleSaveConfig() {
  if (!server.hasArg("plain")) {
    server.send(400, "text/plain", "Missing body");
    return;
  }
  JsonDocument doc;
  if (deserializeJson(doc, server.arg("plain"))) {
    server.send(400, "text/plain", "Bad JSON");
    return;
  }

  String prevSteamId = cfg.steamId;
  cfg.apiKey            = doc["apiKey"] | cfg.apiKey;
  cfg.steamId           = doc["steamId"] | cfg.steamId;
  cfg.apiKey.trim();
  cfg.steamId.trim();
  cfg.screenIntervalSec = constrain((int)(doc["screenInterval"] | cfg.screenIntervalSec), 5, 3600);
  cfg.screenCount       = constrain((int)(doc["screenCount"] | cfg.screenCount), 1, MAX_SCREENS);
  cfg.extraAppIds       = doc["extraAppIds"]    | cfg.extraAppIds;
  cfg.extraAppIds.trim();
  cfg.scanPlayedOnly    = doc["scanPlayedOnly"] | cfg.scanPlayedOnly;

  if (doc["screenNames"].is<JsonArray>()) {
    int i = 0;
    for (JsonVariant v : doc["screenNames"].as<JsonArray>()) {
      if (i >= MAX_SCREENS) break;
      cfg.screenNames[i++] = v.as<String>();
    }
  }

  if (doc["metrics"].is<JsonObject>()) {
    JsonObject mObj = doc["metrics"].as<JsonObject>();
    for (int i = 0; i < NUM_METRICS; i++) {
      if (mObj[METRIC_KEYS[i]].is<JsonObject>()) {
        JsonObject m = mObj[METRIC_KEYS[i]].as<JsonObject>();
        cfg.metrics[i].enabled   = m["enabled"]   | cfg.metrics[i].enabled;
        cfg.metrics[i].screen    = constrain((int)(m["screen"] | cfg.metrics[i].screen), 1, MAX_SCREENS);
        cfg.metrics[i].placement = constrain((int)(m["placement"] | cfg.metrics[i].placement), 1, 4);
        cfg.metrics[i].size      = constrain((int)(m["size"] | cfg.metrics[i].size), 0, 1);
      }
    }
  }

  // If SteamID changed, clear achievement cache so old account's games aren't mixed in
  if (prevSteamId.length() > 0 && prevSteamId != cfg.steamId && littleFsOk) {
    LittleFS.remove(CACHE_PATH);
  }

  if (!saveConfig()) {
    server.send(500, "text/plain", "Failed to save /config.json");
    return;
  }

  server.send(200, "text/plain", "Saved! Rebooting...");
  delay(800);
  ESP.restart();
}

void handleSaveWifi() {
  if (!server.hasArg("plain")) {
    server.send(400, "text/plain", "Missing body");
    return;
  }
  JsonDocument doc;
  if (deserializeJson(doc, server.arg("plain"))) {
    server.send(400, "text/plain", "Bad JSON");
    return;
  }
  String ssid = doc["ssid"] | "";
  String pass = doc["pass"] | "";
  if (ssid.length() == 0) {
    server.send(400, "text/plain", "SSID required");
    return;
  }

  cfg.wifiSsid = ssid;
  if (pass.length() > 0 || apModeActive) {
    cfg.wifiPass = pass;
  }
  saveConfig();

  server.send(200, "text/plain", "Wi-Fi saved! Rebooting to connect...");
  delay(800);
  ESP.restart();
}

void handleRefreshNow() {
  forceRefreshFlag = true;
  server.send(200, "text/plain", "Refresh queued — scanning next batch shortly.");
}

void handleRescan() {
  forceRescanFlag = true;
  server.send(200, "text/plain", "Cache clear & full rescan queued!");
}

void handleCheckApp() {
  if (!server.hasArg("appid")) {
    server.send(400, "text/plain", "Usage: /check?appid=1623730");
    return;
  }
  uint32_t id = (uint32_t)server.arg("appid").toInt();
  String url = "https://api.steampowered.com/ISteamUserStats/GetPlayerAchievements/v1/?appid="
               + String(id) + "&key=" + cfg.apiKey + "&steamid=" + cfg.steamId;
  AchCounterStream counter;
  String errBody;
  int code = streamCheckAchievements(url, counter, errBody);

  JsonDocument doc;
  doc["appid"]       = id;
  doc["httpCode"]    = code;
  doc["unlocked"]    = counter.unlocked;
  doc["locked"]      = counter.locked;
  doc["total"]       = counter.unlocked + counter.locked;
  doc["completed"]   = (code == 200 && (counter.unlocked + counter.locked) > 0 && counter.locked == 0);
  doc["gameName"]    = counter.gameName;
  doc["bytes"]       = counter.totalBytes;
  doc["snippet"]     = (code == 200) ? counter.headSnippet : errBody.substring(0, 140);

  // Also check if it's in gamesList and its cached state
  bool inList = false;
  for (const auto& g : gamesList) {
    if (g.appid == id) {
      inList = true;
      doc["inOwnedList"] = true;
      doc["playtimeMin"] = g.playtime;
      doc["cachedChecked"] = g.checked;
      doc["cachedCompleted"] = g.completed;
      break;
    }
  }
  if (!inList) doc["inOwnedList"] = false;

  String out;
  serializeJsonPretty(doc, out);
  server.send(200, "application/json", out);
}

// ======================== WIFI MANAGEMENT ========================
bool connectToWifi(unsigned long timeoutMs = 15000) {
  if (cfg.wifiSsid.length() == 0) return false;

  WiFi.mode(WIFI_STA);
  WiFi.setHostname(HOSTNAME);
  WiFi.begin(cfg.wifiSsid.c_str(), cfg.wifiPass.c_str());

  drawStatusSplash("Connecting WiFi...", cfg.wifiSsid);
  Serial.printf("[WIFI] Connecting to %s", cfg.wifiSsid.c_str());

  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - start) < timeoutMs) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    apModeActive = false;
    String ip = WiFi.localIP().toString();
    Serial.printf("[WIFI] Connected! IP: %s\n", ip.c_str());
    drawStatusSplash("Connected!", "IP: " + ip, "Web UI ready", "Loading Steam...");
    delay(2000);
    return true;
  }

  Serial.println("[WIFI] Connection failed.");
  return false;
}

void startSetupAP() {
  apModeActive = true;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_SSID, AP_PASS);
  Serial.println("\n=== SETUP AP ACTIVE ===");
  Serial.printf("SSID: %s | PASS: %s | URL: http://192.168.4.1/ui\n", AP_SSID, AP_PASS);
  drawStatusSplash("Wi-Fi Setup Mode",
                   String("SSID: ") + AP_SSID,
                   String("PASS: ") + AP_PASS,
                   "Go: 192.168.4.1/ui");
}

// Keeps WebServer and OLED screen rotation alive during long fetch batches
void serviceBackground() {
  server.handleClient();
  if (!apModeActive && (millis() - lastScreenSwitchMs >= (unsigned long)cfg.screenIntervalSec * 1000UL)) {
    lastScreenSwitchMs = millis();
    currentScreenIdx = (currentScreenIdx + 1) % max((uint8_t)1, cfg.screenCount);
    drawCurrentScreen();
  }
  yield();
}

// ======================== SETUP & LOOP ===========================
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\nSteam Trophy ESP32-S3 (Unlimited Library Edition)");

  // OLED init (try 0x3C, fallback to 0x3D)
  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3D)) {
      Serial.println("[OLED] SSD1306 init failed on 0x3C and 0x3D!");
    }
  }
  drawStatusSplash("Steam Trophy S3", "Booting...");

  // LittleFS init (auto-format if needed)
  littleFsOk = LittleFS.begin(true);
  if (littleFsOk) {
    Serial.printf("[FS] LittleFS mounted. Used %u / %u bytes\n",
                  (unsigned)LittleFS.usedBytes(), (unsigned)LittleFS.totalBytes());
  } else {
    Serial.println("[FS] LittleFS mount failed!");
  }

  loadConfig();

  // Start Wi-Fi or Setup AP
  if (!connectToWifi(15000)) {
    startSetupAP();
  }

  // Register Web Server routes
  server.on("/",           HTTP_GET,  handleRoot);
  server.on("/ui",         HTTP_GET,  handleWifiUi);
  server.on("/getConfig",  HTTP_GET,  handleGetConfig);
  server.on("/wifi",       HTTP_GET,  handleWifiInfo);
  server.on("/status",     HTTP_GET,  handleStatus);
  server.on("/saveConfig", HTTP_POST, handleSaveConfig);
  server.on("/saveWifi",   HTTP_POST, handleSaveWifi);
  server.on("/refreshNow", HTTP_POST, handleRefreshNow);
  server.on("/rescan",     HTTP_POST, handleRescan);
  server.on("/check",      HTTP_GET,  handleCheckApp);
  server.begin();

  if (!apModeActive) {
    Serial.printf("[WEB] UI available at http://%s/\n", WiFi.localIP().toString().c_str());
    drawCurrentScreen();
    lastScreenSwitchMs = millis();
    if (hasValidCredentials()) {
      lastFetchMs = millis();
      runFullFetchCycle();
    }
  }
}

void loop() {
  server.handleClient();

  if (apModeActive) {
    delay(10);
    return;
  }

  // Auto-reconnect Wi-Fi if dropped
  static unsigned long lastReconnectAttempt = 0;
  if (WiFi.status() != WL_CONNECTED && (millis() - lastReconnectAttempt > 30000UL)) {
    lastReconnectAttempt = millis();
    WiFi.reconnect();
  }

  // Handle user-triggered full rescan
  if (forceRescanFlag && !isFetching) {
    forceRescanFlag = false;
    if (littleFsOk) LittleFS.remove(CACHE_PATH);
    for (auto& g : gamesList) {
      g.checked     = false;
      g.completed   = false;
      g.lastMinutes = 0;
    }
    recalcAchievementCounters();
    lastFetchMs = millis();
    runFullFetchCycle();
  }

  // Handle user-triggered refresh or periodic 2-minute fetch
  unsigned long now = millis();
  if (!isFetching && hasValidCredentials() && WiFi.status() == WL_CONNECTED) {
    if (forceRefreshFlag || (now - lastFetchMs >= FETCH_INTERVAL_MS)) {
      forceRefreshFlag = false;
      lastFetchMs = now;
      runFullFetchCycle();
    }
  }

  // Screen rotation
  if (now - lastScreenSwitchMs >= (unsigned long)cfg.screenIntervalSec * 1000UL) {
    lastScreenSwitchMs = now;
    currentScreenIdx = (currentScreenIdx + 1) % max((uint8_t)1, cfg.screenCount);
    drawCurrentScreen();
  }

  delay(10);
}
