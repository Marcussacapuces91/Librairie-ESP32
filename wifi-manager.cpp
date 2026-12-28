#include "wifi-manager.h"

#include <cassert>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "esp_log.h"

// ============================================================================
// Lock
// ============================================================================

WifiManager::Lock::Lock(SemaphoreHandle_t mutex)
    : mutex_(mutex)
{
    assert(mutex_);

    configASSERT(
        xSemaphoreTake(mutex_, portMAX_DELAY) == pdTRUE
    );
}

WifiManager::Lock::~Lock() {
    configASSERT(
        xSemaphoreGive(mutex_) == pdTRUE
    );
}

// ============================================================================
// Constructor
// ============================================================================

WifiManager::WifiManager() {
    mutex = xSemaphoreCreateMutex();
    assert(mutex);

    events = xEventGroupCreate();
    assert(events);
}

void WifiManager::connect() {
    Lock lock(mutex);

    assert(initialized);

    // If an explicit connection failed, restore the
    // previously known configuration.
    if (pendingCredentials) {
        restorePreviousConfigLocked();
    }

    // Already connected or connecting.
    if (wifiStarted && status != Status::Failed)
        return;

    // Restart after a previous failure.
    if (wifiStarted)
        stopLocked();

    startLocked();
}

void WifiManager::connect(
    const Credentials& credentials
) {
    // Validate supplied credentials.
    if (credentials.ssid.empty() ||
        credentials.ssid.size() > 32 ||
        credentials.password.size() > 64) {

        ESP_LOGE(TAG, "Invalid WiFi credentials");
        abort();
    }

    Lock lock(mutex);

    assert(initialized);

    // Stop current connection before reconfiguration.
    if (wifiStarted)
        stopLocked();

    // Restore the previous known configuration if
    // another explicit attempt was pending.
    if (pendingCredentials)
        restorePreviousConfigLocked();

    // Save the currently configured credentials.
    ESP_ERROR_CHECK(
        esp_wifi_get_config(
            WIFI_IF_STA,
            &previousConfig
        )
    );

    previousConfigValid = true;

    // Use RAM storage while testing the new credentials.
    ESP_ERROR_CHECK(
        esp_wifi_set_storage(WIFI_STORAGE_RAM)
    );

    wifi_config_t cfg{};

    std::memcpy(
        cfg.sta.ssid,
        credentials.ssid.data(),
        credentials.ssid.size()
    );

    std::memcpy(
        cfg.sta.password,
        credentials.password.data(),
        credentials.password.size()
    );

    cfg.sta.threshold.authmode =
        credentials.minAuthMode;

    // Support WPA3 SAE password element methods.
    cfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;

    ESP_ERROR_CHECK(
        esp_wifi_set_config(WIFI_IF_STA, &cfg)
    );

    pendingCredentials = true;

    ESP_LOGI(
        TAG,
        "Connecting with new credentials"
    );

    startLocked();
}

void WifiManager::startLocked() {
    if (wifiStarted)
        return;

    stopping = false;
    retry = 0;

    xEventGroupClearBits(
        events,
        BIT_CONNECTED | BIT_FAILED
    );

    status = Status::Connecting;

    ESP_ERROR_CHECK(esp_wifi_start());

    wifiStarted = true;

    ESP_LOGI(TAG, "WiFi started");
}

void WifiManager::stopLocked() {
    if (!wifiStarted)
        return;

    stopping = true;

    ESP_LOGI(TAG, "Stopping WiFi");

    ESP_ERROR_CHECK(esp_wifi_stop());

    wifiStarted = false;

    xEventGroupClearBits(events, BIT_CONNECTED);
    xEventGroupSetBits(events, BIT_FAILED);

    status = Status::Ready;
}

void WifiManager::eventHandler(
    void* arg,
    esp_event_base_t base,
    int32_t id,
    void* data
) {
    assert(arg);

    auto& self = *static_cast<WifiManager*>(arg);

    Lock lock(self.mutex);

    if (!self.initialized || self.stopping)
        return;

    if (
        base == WIFI_EVENT &&
        id == WIFI_EVENT_STA_START
    ) {
        self.onStaStart();
    }
    else if (
        base == WIFI_EVENT &&
        id == WIFI_EVENT_STA_DISCONNECTED
    ) {
        self.onStaDisconnected(
            *static_cast<const wifi_event_sta_disconnected_t*>(
                data
            )
        );
    }
    else if (
        base == IP_EVENT &&
        id == IP_EVENT_STA_GOT_IP
    ) {
        self.onGotIp(
            *static_cast<const ip_event_got_ip_t*>(
                data
            )
        );
    }
}

void WifiManager::onStaStart() {
    ESP_LOGI(TAG, "STA started");

    wifi_config_t cfg{};

    ESP_ERROR_CHECK(
        esp_wifi_get_config(WIFI_IF_STA, &cfg)
    );

    // No SSID means there is nothing to connect to.
    if (cfg.sta.ssid[0] == '\0') {
        ESP_LOGW(TAG, "No SSID configured");

        status = Status::Failed;

        xEventGroupSetBits(events, BIT_FAILED);
        return;
    }

    status = Status::Connecting;

    ESP_ERROR_CHECK(esp_wifi_connect());
}

void WifiManager::onStaDisconnected(
    const wifi_event_sta_disconnected_t& evt
) {
    xEventGroupClearBits(events, BIT_CONNECTED);

    ESP_LOGW(
        TAG,
        "STA disconnected, reason=%d",
        evt.reason
    );

    if (stopping || !wifiStarted)
        return;

    if (retry < MAX_RETRIES) {
        ++retry;

        status = Status::Reconnecting;

        ESP_LOGI(
            TAG,
            "Retry %d/%d",
            retry,
            MAX_RETRIES
        );

        ESP_ERROR_CHECK(esp_wifi_connect());
        return;
    }

    ESP_LOGE(
        TAG,
        "Connection failed after %d retries",
        MAX_RETRIES
    );

    status = Status::Failed;

    xEventGroupSetBits(events, BIT_FAILED);
}

void WifiManager::onGotIp(
    const ip_event_got_ip_t& evt
) {
    ESP_LOGI(
        TAG,
        "Got IP " IPSTR,
        IP2STR(&evt.ip_info.ip)
    );

    retry = 0;

    // Persist explicitly supplied credentials only
    // after successful IP acquisition.
    if (pendingCredentials)
        commitCredentialsLocked();

    status = Status::Connected;

    xEventGroupClearBits(events, BIT_FAILED);
    xEventGroupSetBits(events, BIT_CONNECTED);
}

void WifiManager::commitCredentialsLocked() {
    if (!pendingCredentials)
        return;

    wifi_config_t cfg{};

    ESP_ERROR_CHECK(
        esp_wifi_get_config(WIFI_IF_STA, &cfg)
    );

    // Switch to persistent storage.
    ESP_ERROR_CHECK(
        esp_wifi_set_storage(WIFI_STORAGE_FLASH)
    );

    // Save the validated configuration in NVS.
    ESP_ERROR_CHECK(
        esp_wifi_set_config(WIFI_IF_STA, &cfg)
    );

    pendingCredentials = false;
    previousConfigValid = false;

    ESP_LOGI(
        TAG,
        "WiFi credentials persisted in NVS"
    );
}

void WifiManager::restorePreviousConfigLocked() {
    if (!pendingCredentials)
        return;

    if (previousConfigValid) {
        // Restore the previous configuration in RAM.
        ESP_ERROR_CHECK(
            esp_wifi_set_storage(WIFI_STORAGE_RAM)
        );

        ESP_ERROR_CHECK(
            esp_wifi_set_config(
                WIFI_IF_STA,
                &previousConfig
            )
        );
    }

    // Future validated configurations can be persisted.
    ESP_ERROR_CHECK(
        esp_wifi_set_storage(WIFI_STORAGE_FLASH)
    );

    pendingCredentials = false;
    previousConfigValid = false;

    ESP_LOGI(
        TAG,
        "Previous WiFi configuration restored"
    );
}

bool WifiManager::waitForIP(unsigned timeout) {
    const EventBits_t bits = xEventGroupWaitBits(
        events,
        BIT_CONNECTED | BIT_FAILED,
        pdFALSE,
        pdFALSE,
        pdMS_TO_TICKS(timeout)
    );

    return (bits & BIT_CONNECTED) != 0;
}

esp_netif_ip_info_t WifiManager::connectAndWaitIP(
    unsigned timeout
) {
    connect();

    if (!waitForIP(timeout)) {
        ESP_LOGE(
            TAG,
            "Unable to establish WiFi connection"
        );

        abort();
    }

    return getIPInfo();
}

esp_netif_ip_info_t WifiManager::connectAndWaitIP(
    const Credentials& credentials,
    unsigned timeout
) {
    connect(credentials);

    if (!waitForIP(timeout)) {
        ESP_LOGE(
            TAG,
            "Unable to connect with supplied credentials"
        );

        abort();
    }

    return getIPInfo();
}

void WifiManager::stop() {
    Lock lock(mutex);

    if (!initialized)
        return;

    stopLocked();
}

void WifiManager::clearCredentials() {
    Lock lock(mutex);

    assert(initialized);

    ESP_LOGW(TAG, "Clearing WiFi credentials");

    stopLocked();

    // Discard any pending explicit configuration.
    pendingCredentials = false;
    previousConfigValid = false;

    ESP_ERROR_CHECK(
        esp_wifi_set_storage(WIFI_STORAGE_FLASH)
    );

    ESP_ERROR_CHECK(esp_wifi_restore());

    ESP_ERROR_CHECK(
        esp_wifi_set_mode(WIFI_MODE_STA)
    );

    retry = 0;

    xEventGroupClearBits(
        events,
        BIT_CONNECTED | BIT_FAILED
    );

    status = Status::Ready;

    ESP_LOGI(TAG, "WiFi credentials cleared");
}

WifiManager::Status WifiManager::getStatus() const noexcept {
    return status.load(std::memory_order_relaxed);
}

esp_netif_ip_info_t WifiManager::getIPInfo() const {
    Lock lock(mutex);

    assert(sta_netif);

    esp_netif_ip_info_t info{};

    ESP_ERROR_CHECK(
        esp_netif_get_ip_info(sta_netif, &info)
    );

    return info;
}

wifi_ap_record_t WifiManager::getAPInfo() const {
    Lock lock(mutex);

    wifi_ap_record_t record{};

    ESP_ERROR_CHECK(
        esp_wifi_sta_get_ap_info(&record)
    );

    return record;
}

void WifiManager::unregisterHandlers() {
    if (hStaStart) {
        ESP_ERROR_CHECK(
            esp_event_handler_instance_unregister(
                WIFI_EVENT,
                WIFI_EVENT_STA_START,
                hStaStart
            )
        );

        hStaStart = nullptr;
    }

    if (hStaDisconnected) {
        ESP_ERROR_CHECK(
            esp_event_handler_instance_unregister(
                WIFI_EVENT,
                WIFI_EVENT_STA_DISCONNECTED,
                hStaDisconnected
            )
        );

        hStaDisconnected = nullptr;
    }

    if (hGotIp) {
        ESP_ERROR_CHECK(
            esp_event_handler_instance_unregister(
                IP_EVENT,
                IP_EVENT_STA_GOT_IP,
                hGotIp
            )
        );

        hGotIp = nullptr;
    }
}

WifiManager::~WifiManager() {
    // The application must guarantee that no other task
    // is currently using this object.

    unregisterHandlers();

    {
        Lock lock(mutex);

        if (wifiStarted)
            stopLocked();

        if (initialized) {
            ESP_ERROR_CHECK(esp_wifi_deinit());
            initialized = false;
        }

        if (sta_netif) {
            esp_netif_destroy_default_wifi(sta_netif);
            sta_netif = nullptr;
        }

        status = Status::NotStarted;
    }

    if (events) {
        vEventGroupDelete(events);
        events = nullptr;
    }

    if (mutex) {
        vSemaphoreDelete(mutex);
        mutex = nullptr;
    }
}

