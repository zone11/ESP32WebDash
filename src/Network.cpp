// WiFi station with setup-hotspot fallback, captive portal, optional login.
#include "ESP32WebDash.h"

#include <DNSServer.h>
#include <ESPAsyncWebServer.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_sntp.h>
#include <time.h>
#if WEBDASH_IPV6
#include <esp_netif.h>
#endif

namespace webdash {

static constexpr uint32_t AP_RETRY_MS = 30000;     // STA retry while the hotspot is idle
static constexpr uint32_t AP_LINGER_MS = 60000;    // keep the hotspot after STA came back
static const char* AUTH_USER = "admin";

void ESP32WebDash::startWifi() {
  String host = hostname();
  WiFi.persistent(false);  // credentials live in our NVS namespace, not the IDF one
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(host.c_str());
  WiFi.setAutoReconnect(true);
  WiFi.onEvent([this, host](WiFiEvent_t, WiFiEventInfo_t) {
    staWarned_ = false;
    log('I', "WiFi connected: http://%s  (http://%s.local)", WiFi.localIP().toString().c_str(), host.c_str());
#if WEBDASH_IPV6
    // DHCP has just written its DNS server to slot 0; Router Advertisements overwrite it later.
    esp_netif_dns_info_t d;
    esp_netif_t* sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    dns4_ = sta && esp_netif_get_dns_info(sta, ESP_NETIF_DNS_MAIN, &d) == ESP_OK &&
            d.ip.type == ESP_IPADDR_TYPE_V4 ? d.ip.u_addr.ip4.addr : 0;
#endif
  }, ARDUINO_EVENT_WIFI_STA_GOT_IP);
#if WEBDASH_IPV6
  if (ipv6_->asBool()) {
    WiFi.onEvent([this](WiFiEvent_t, WiFiEventInfo_t) {
      for (const String& a : ipv6Addresses()) log('I', "IPv6 address: %s", a.c_str());
    }, ARDUINO_EVENT_WIFI_STA_GOT_IP6);
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    WiFi.STA.enableIPv6(true);
#else
    WiFi.enableIpV6();
#endif
  }
  WiFi.onEvent([this](WiFiEvent_t, WiFiEventInfo_t) { dns4_ = 0; }, ARDUINO_EVENT_WIFI_STA_LOST_IP);
#endif
  WiFi.onEvent([this](WiFiEvent_t, WiFiEventInfo_t info) {
    dns4_ = 0;
    if (staWarned_) return;  // retries fail every few seconds; report once per outage
    staWarned_ = true;
    log('W', "WiFi disconnected (reason %u), retrying", info.wifi_sta_disconnected.reason);
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);

  String ssid = ssid_->asString();
  if (ssid.length()) WiFi.begin(ssid.c_str(), pass_->asString().c_str());
  else log('W', "no WiFi configured");
  staLostAt_ = millis();
  if (MDNS.begin(host.c_str())) MDNS.addService("http", "tcp", cfg_.port);
}

// Link-local and global addresses of the station interface (empty while IPv6 is off).
std::vector<String> ESP32WebDash::ipv6Addresses() const {
  std::vector<String> out;
#if WEBDASH_IPV6
  if (!ipv6_->asBool() || WiFi.status() != WL_CONNECTED) return out;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  for (IPAddress a : {WiFi.STA.linkLocalIPv6(), WiFi.STA.globalIPv6()})
    if (a != IPAddress(IPv6)) out.push_back(a.toString());
#else
  IPv6Address a = WiFi.localIPv6();
  if (a.toString() != "0000:0000:0000:0000:0000:0000:0000:0000") out.push_back(a.toString());
#endif
#endif
  return out;
}

#if WEBDASH_IPV6
// lwIP writes RDNSS servers from every Router Advertisement into DNS slots 0 and 1, replacing the
// DHCP server; if those resolvers are unreachable, all lookups fail. Put the DHCP server back first.
void ESP32WebDash::keepDns4First() {
  esp_netif_t* sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  esp_netif_dns_info_t main;
  if (!sta || esp_netif_get_dns_info(sta, ESP_NETIF_DNS_MAIN, &main) != ESP_OK) return;
  if (main.ip.type == ESP_IPADDR_TYPE_V4 && main.ip.u_addr.ip4.addr == dns4_) return;
  esp_netif_dns_info_t v4 = {};
  v4.ip.type = ESP_IPADDR_TYPE_V4;
  v4.ip.u_addr.ip4.addr = dns4_;
  if (esp_netif_set_dns_info(sta, ESP_NETIF_DNS_MAIN, &v4) != ESP_OK) return;
  if (main.ip.type == ESP_IPADDR_TYPE_V6) esp_netif_set_dns_info(sta, ESP_NETIF_DNS_BACKUP, &main);
  if (!dnsFixLogged_) log('I', "IPv6: keeping IPv4 DNS %s first", IPAddress(dns4_).toString().c_str());
  dnsFixLogged_ = true;
}
#endif

void ESP32WebDash::startAp() {
  String ssid = hostname();
  String pass = apPass_->asString();
  WiFi.setAutoReconnect(false);  // STA scans would make the hotspot hop channels
  WiFi.mode(WIFI_AP_STA);
  bool ok = WiFi.softAP(ssid.c_str(), pass.length() >= 8 ? pass.c_str() : nullptr);
  if (!ok) { log('E', "setup hotspot failed to start"); return; }
  if (!dns_) dns_ = new DNSServer();
  dns_->setErrorReplyCode(DNSReplyCode::NoError);
  dns_->start(53, "*", WiFi.softAPIP());
  apActive_ = true;
  lastRetry_ = millis();
  log('W', "setup hotspot '%s' active: http://%s", ssid.c_str(), WiFi.softAPIP().toString().c_str());
}

void ESP32WebDash::stopAp() {
  if (dns_) dns_->stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  apActive_ = false;
  log('I', "setup hotspot closed");
}

// Called every 500 ms from the service task.
void ESP32WebDash::wifiTick() {
  uint32_t now = millis();
  bool up = WiFi.status() == WL_CONNECTED;
  if (up) {
    if (!staUpAt_) { staUpAt_ = now; startTime(); }  // first tick after a (re)connect
    staLostAt_ = 0;
#if WEBDASH_IPV6
    if (dns4_ && ipv6_->asBool()) keepDns4First();
#endif
    if (apActive_ && now - staUpAt_ > AP_LINGER_MS && WiFi.softAPgetStationNum() == 0) stopAp();
    return;
  }
  staUpAt_ = 0;
  if (!staLostAt_) staLostAt_ = now;
  String ssid = ssid_->asString();
  if (!apActive_) {
    if (apFallback_->asBool() && (ssid.isEmpty() || now - staLostAt_ > cfg_.apFallbackMs)) startAp();
    return;
  }
  // Hotspot active: retry the network only while nobody is using the hotspot.
  if (ssid.length() && WiFi.softAPgetStationNum() == 0 && now - lastRetry_ > AP_RETRY_MS) {
    lastRetry_ = now;
    WiFi.begin(ssid.c_str(), pass_->asString().c_str());
  }
}

// Requests arriving over the hotspot for a foreign host (OS connectivity checks,
// any URL typed in the browser) are redirected to the UI, which opens the captive portal.
bool ESP32WebDash::captiveRedirect(AsyncWebServerRequest* req) {
  if (!apActive_ || req->client()->localIP() != WiFi.softAPIP()) return false;
  String host = req->host();
  String ip = WiFi.softAPIP().toString();
  if (host == ip || host.startsWith(ip + ":") || host.equalsIgnoreCase(hostname() + ".local")) return false;
  req->redirect("http://" + ip + "/");
  return true;
}

// ---------------------------------------------------------------- time

ESP32WebDash& ESP32WebDash::enableTime(const char* server, const char* tz) {
  timeOn_ = true; defNtp_ = server ? server : ""; defTz_ = tz ? tz : "UTC0";
  return *this;
}

// POSIX TZ rules (value) for the time zone dropdown, from the IANA tz database (2025).
static const char* const TIME_ZONES[][2] = {
  {"UTC0", "UTC"},
  {"GMT0BST,M3.5.0/1,M10.5.0", "London, Dublin (GMT/BST)"},
  {"WET0WEST,M3.5.0/1,M10.5.0", "Lisbon, Canary Islands (WET/WEST)"},
  {"CET-1CEST,M3.5.0,M10.5.0/3", "Zurich, Berlin, Paris, Rome (CET/CEST)"},
  {"EET-2EEST,M3.5.0/3,M10.5.0/4", "Athens, Helsinki, Kyiv (EET/EEST)"},
  {"WAT-1", "Lagos (WAT)"},
  {"SAST-2", "Johannesburg (SAST)"},
  {"<+03>-3", "Istanbul (UTC+3)"},
  {"MSK-3", "Moscow (MSK)"},
  {"<+04>-4", "Dubai (UTC+4)"},
  {"IST-5:30", "India (IST)"},
  {"<+07>-7", "Bangkok, Jakarta (UTC+7)"},
  {"CST-8", "China (CST)"},
  {"<+08>-8", "Singapore (UTC+8)"},
  {"AWST-8", "Perth (AWST)"},
  {"JST-9", "Tokyo (JST)"},
  {"ACST-9:30ACDT,M10.1.0,M4.1.0/3", "Adelaide (ACST/ACDT)"},
  {"AEST-10", "Brisbane (AEST)"},
  {"AEST-10AEDT,M10.1.0,M4.1.0/3", "Sydney, Melbourne (AEST/AEDT)"},
  {"NZST-12NZDT,M9.5.0,M4.1.0/3", "Auckland (NZST/NZDT)"},
  {"HST10", "Honolulu (HST)"},
  {"AKST9AKDT,M3.2.0,M11.1.0", "Anchorage (AKST/AKDT)"},
  {"PST8PDT,M3.2.0,M11.1.0", "US Pacific (PST/PDT)"},
  {"MST7", "Phoenix (MST)"},
  {"MST7MDT,M3.2.0,M11.1.0", "US Mountain (MST/MDT)"},
  {"CST6", "Mexico City (CST)"},
  {"CST6CDT,M3.2.0,M11.1.0", "US Central (CST/CDT)"},
  {"EST5EDT,M3.2.0,M11.1.0", "US Eastern (EST/EDT)"},
  {"AST4ADT,M3.2.0,M11.1.0", "Halifax (AST/ADT)"},
  {"<-03>3", "São Paulo, Buenos Aires (UTC-3)"},
};

void ESP32WebDash::addTimeSettings() {
  std::vector<std::pair<String, String>> zones;
  bool known = false;
  for (auto& z : TIME_ZONES) { zones.emplace_back(z[0], z[1]); known |= defTz_ == z[0]; }
  if (!known) zones.emplace_back(defTz_, defTz_);  // the app's own default rule
  group("Time", "Clock synchronisation over the internet.");
  ntpServer_ = &addText("ntp_server", "NTP server", defNtp_.c_str()).maxLength(64);
  tz_ = &addSelect("timezone", "Time zone", defTz_.c_str(), zones).help("Daylight saving time switches automatically.");
  ntpServer_->onChange([this](Setting&) { startTime(); });
  tz_->onChange([this](Setting&) { startTime(); });
  timeSync_ = &addLabel("time_sync", "Last time sync").icon("clock").group("Time");
  timeSync_->set("not synced");
}

static Value* syncValue = nullptr;  // SNTP's callback has no context argument

static void onTimeSync(struct timeval*) {
  if (!syncValue) return;
  time_t t = time(nullptr);
  struct tm lt;
  char buf[32];
  localtime_r(&t, &lt);
  strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", &lt);
  syncValue->set(buf);
}

// Non-blocking: SNTP runs in the lwIP task. Called after each connect and when a time setting changes.
void ESP32WebDash::startTime() {
  if (!timeOn_ || WiFi.status() != WL_CONNECTED) return;
  Lock l(*this);
  String host = ntpServer_->asString(), tz = tz_->asString();
  if (host.isEmpty()) return;
  // shortcut: the old string leaks when the server setting changes (rare, <= 65 bytes); SNTP may still read it.
  if (!ntpHost_ || host != ntpHost_) ntpHost_ = strdup(host.c_str());
  syncValue = timeSync_;
  sntp_set_time_sync_notification_cb(onTimeSync);
  configTzTime(tz.length() ? tz.c_str() : "UTC0", ntpHost_);
  log('I', "time: SNTP %s, TZ %s", ntpHost_, tz.c_str());
}

void ESP32WebDash::updateAuth() {
  Lock l(*this);
  if (!auth_) {
    auth_ = new AsyncAuthenticationMiddleware();
    auth_->setAuthType(AsyncAuthType::AUTH_BASIC);
    auth_->setRealm(name_.c_str());
    auth_->setUsername(AUTH_USER);
  }
  auth_->setPassword(authPass_->str_.c_str());
  auth_->generateHash();
}

bool ESP32WebDash::authorized(AsyncWebServerRequest* req) {
  Lock l(*this);
  if (authOn_->num_ == 0 || authPass_->str_.isEmpty()) return true;
  return auth_->allowed(req);
}

}  // namespace webdash
