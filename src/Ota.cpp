// Firmware and filesystem updates via HTTP upload (multipart, field "file").
#include "ESP32WebDash.h"

#include <ESPAsyncWebServer.h>
#include <LittleFS.h>
#include <Update.h>

namespace webdash {

static constexpr uint8_t ESP_IMAGE_MAGIC = 0xE9;

// One upload at a time. Other uploads never touch the owner's state: their chunks are ignored and they get 409.
void ESP32WebDash::otaRoutes() {
  for (int kind = 0; kind < 2; kind++) {
    const bool fs = kind == 1;
    server_->on(fs ? "/api/ota/fs" : "/api/ota/firmware", HTTP_POST,
        [this](AsyncWebServerRequest* req) {
          if (!authorized(req)) return req->requestAuthentication(AsyncAuthType::AUTH_BASIC, name_.c_str());
          if (otaReq_ != req) return sendError(req, otaReq_ ? 409 : 400, otaReq_ ? "Another update is running" : "No file uploaded");
          if (otaError_.length() || Update.hasError()) {
            String err = otaError_.length() ? otaError_ : String(Update.errorString());
            log('E', "update failed: %s", err.c_str());
            if (Update.isRunning()) Update.abort();
            otaReq_ = nullptr;
            return sendError(req, 400, err);
          }
          log('I', "update complete, restarting");
          JsonDocument doc; doc["ok"] = true; sendJson(req, doc);
          defer([] { delay(800); ESP.restart(); });
        },
        [this, fs](AsyncWebServerRequest* req, const String& name, size_t index, uint8_t* data, size_t len, bool final) {
          // The login middleware only runs after the whole body is parsed, so check every chunk here. Shared OTA
          // state is not touched: the middleware then answers 401 and the final handler never runs.
          if (!authorized(req)) {
            if (index == 0) log('W', "update rejected: not logged in");
            return;
          }
          if (index == 0) {
            if (otaReq_) { log('W', "update rejected: another update is running"); return; }
            otaReq_ = req;
            otaError_ = "";
            // A client that drops mid-upload must not leave the update locked or half written.
            req->onDisconnect([this, req] {
              if (otaReq_ != req) return;
              if (Update.isRunning()) { Update.abort(); log('W', "update aborted: client disconnected"); }
              // After a successful update stay locked until the restart: a new upload would overwrite the new image.
              else if (otaError_.isEmpty()) return;
              otaReq_ = nullptr;
            });
            if (len && (data[0] == ESP_IMAGE_MAGIC) == fs) {
              otaError_ = fs ? "This is a firmware image, not a filesystem image" : "Not a firmware image";
              return;
            }
            if (fs) LittleFS.end();
            log('I', "update started: %s (%s)", name.c_str(), fs ? "filesystem" : "firmware");
            if (!Update.begin(UPDATE_SIZE_UNKNOWN, fs ? U_SPIFFS : U_FLASH)) { otaError_ = Update.errorString(); return; }
          }
          if (otaReq_ != req || otaError_.length()) return;
          if (Update.write(data, len) != len) { otaError_ = Update.errorString(); Update.abort(); return; }
          if (final && !Update.end(true)) otaError_ = Update.errorString();
        });
  }
}

}  // namespace webdash
