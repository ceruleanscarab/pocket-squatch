#include "netjoin.hpp"

#include <cstring>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

namespace netjoin {

namespace {

const char* TAG = "net";
constexpr EventBits_t kGotIp = 1, kGaveUp = 2;
EventGroupHandle_t gNet = nullptr;
int gRetries = 0;
int gReason = 0;       // the last disconnect's reason (wifi_err_reason_t), 0 if none
bool gLinked = false;  // the router let it on (so a failure after this is about the address)
Why gWhy = Why::None;

Why whyFor(int reason, bool linked, bool gotIp) {
    if (gotIp) return Why::None;
    switch (reason) {
        case 0: return linked ? Why::NoAddress : Why::Other;
        case WIFI_REASON_NO_AP_FOUND:
        case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
        case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
        case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
            return Why::NotFound;
        case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
        case WIFI_REASON_HANDSHAKE_TIMEOUT:
        case WIFI_REASON_AUTH_FAIL:
        case WIFI_REASON_MIC_FAILURE:
        case WIFI_REASON_802_1X_AUTH_FAILED:
            return Why::Password;
        case WIFI_REASON_AUTH_EXPIRE:
        case WIFI_REASON_ASSOC_EXPIRE:
        case WIFI_REASON_ASSOC_TOOMANY:
        case WIFI_REASON_ASSOC_FAIL:
        case WIFI_REASON_CONNECTION_FAIL:
        case WIFI_REASON_AUTH_LEAVE:
        case WIFI_REASON_ASSOC_LEAVE:
            return Why::NoAnswer;
        case WIFI_REASON_BEACON_TIMEOUT:
            return Why::Weak;
        default: return Why::Other;
    }
}
esp_netif_t* gNetif = nullptr;
esp_event_handler_instance_t gWifiHandler, gIpHandler;

void onNetEvent(void*, esp_event_base_t base, int32_t id, void* data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        gLinked = true;
        gReason = 0;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (data) gReason = static_cast<const wifi_event_sta_disconnected_t*>(data)->reason;
        gLinked = false;
        if (++gRetries < 5) esp_wifi_connect();
        else xEventGroupSetBits(gNet, kGaveUp);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(gNet, kGotIp);
    }
}

}  // namespace

bool join(const char* ssid, const char* password) {
    if (!gNet) gNet = xEventGroupCreate();
    xEventGroupClearBits(gNet, kGotIp | kGaveUp);
    gRetries = 0;
    gReason = 0;
    gLinked = false;
    gNetif = esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&init);
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, onNetEvent, nullptr, &gWifiHandler);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, onNetEvent, nullptr, &gIpHandler);

    wifi_config_t cfg{};
    std::strncpy(reinterpret_cast<char*>(cfg.sta.ssid), ssid, sizeof cfg.sta.ssid);
    std::strncpy(reinterpret_cast<char*>(cfg.sta.password), password ? password : "", sizeof cfg.sta.password);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &cfg);
    esp_wifi_start();

    EventBits_t bits = xEventGroupWaitBits(gNet, kGotIp | kGaveUp, pdFALSE, pdFALSE, pdMS_TO_TICKS(30000));
    gWhy = whyFor(gReason, gLinked, bits & kGotIp);
    if (!(bits & kGotIp)) ESP_LOGW(TAG, "couldn't join Wi-Fi \"%s\": reason %d", ssid, gReason);
    return bits & kGotIp;
}

Why why() { return gWhy; }
int whyCode() { return gWhy == Why::None ? 0 : gReason; }

void leave() {
    esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, gWifiHandler);
    esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, gIpHandler);
    esp_wifi_stop();
    esp_wifi_deinit();
    if (gNetif) esp_netif_destroy_default_wifi(gNetif);
    gNetif = nullptr;
}

}  // namespace netjoin
