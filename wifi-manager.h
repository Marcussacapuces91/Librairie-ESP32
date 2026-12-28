/**
 * @file wifi-manager.h
 * @brief High-level RAII WiFi controller for ESP32 STA mode.
 *
 * Provides two connection modes:
 * - Automatic connection using credentials stored in NVS.
 * - Explicit connection using supplied credentials.
 *
 * New credentials are persisted only after successful IP acquisition.
 *
 * SmartConfig and other provisioning mechanisms are intentionally
 * outside the scope of this class.
 *
 * Requirements:
 * - C++20
 * - ESP-IDF 6.x
 * - NVS initialized by the application
 * - Default ESP-IDF event loop created before begin()
 *
 * Threading contract:
 * - Lifecycle methods must not be called concurrently with destruction.
 * - Public mutating methods must not be called from virtual callbacks.
 * - Virtual callbacks execute in the ESP-IDF event loop task.
 * - getStatus() can be called from any task.
 *
 * Only one WifiManager may own the ESP-IDF WiFi driver at a time.
 *
 * @author Marc SIBERT
 * @copyright (c) 2026 by M. SIBERT.
 * @version 2.0
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"

/**
 * @class WifiManager
 * @brief Manages the ESP32 WiFi station interface.
 *
 * The class owns:
 * - The default STA network interface.
 * - The ESP-IDF WiFi driver.
 * - Its event handler registrations.
 * - Its FreeRTOS synchronization objects.
 *
 * It does not own:
 * - The global ESP-IDF event loop.
 * - The global ESP-NETIF initialization.
 * - The NVS subsystem.
 *
 * The application must initialize these shared services.
 */
class WifiManager {
    static constexpr const char* TAG = "WIFI";

public:

    /**
     * @brief Current connection state.
     *
     * Connected means that an IPv4 address has been obtained.
     * Failed means that the retry limit has been reached.
     */
    enum class Status : std::uint8_t {
        NotStarted,
        Ready,
        Connecting,
        Connected,
        Reconnecting,
        Failed
    };

    /**
     * @brief WiFi credentials and security requirements.
     *
     * minAuthMode is the minimum accepted AP authentication mode,
     * not an exact authentication protocol selection.
     *
     * SSID is limited to 32 bytes.
     * Password is limited to 64 bytes.
     */
    struct Credentials {
        std::string ssid;
        std::string password;

        wifi_auth_mode_t minAuthMode = WIFI_AUTH_WPA2_PSK;
    };

    /**
     * @brief Constructs the manager.
     *
     * Allocates only the synchronization objects.
     * Does not initialize or start WiFi.
     */
    WifiManager();

    /**
     * @brief Releases all resources owned by the manager.
     *
     * The caller must ensure that no other task is using the object.
     */
    virtual ~WifiManager();

    // Resource-owning objects cannot be copied or moved.
    WifiManager(const WifiManager&) = delete;
    WifiManager& operator=(const WifiManager&) = delete;

    WifiManager(WifiManager&&) = delete;
    WifiManager& operator=(WifiManager&&) = delete;

    /**
     * @brief Initializes the WiFi stack and registers event handlers.
     *
     * Does not start the WiFi driver.
     *
     * Must be called after esp_netif_init() and
     * esp_event_loop_create_default().
     *
     * Repeated calls have no effect.
     */
    void begin();

    /**
     * @brief Starts WiFi using the current stored configuration.
     *
     * Normally uses the credentials loaded from NVS.
     *
     * If a previous explicit connection failed, the previous
     * configuration is restored before reconnecting.
     *
     * This method is asynchronous.
     */
    void connect();

    /**
     * @brief Starts WiFi with explicitly supplied credentials.
     *
     * The new configuration is initially stored in RAM.
     * It is persisted in NVS only after successful IP acquisition.
     *
     * @param credentials New WiFi configuration.
     *
     * @note Stops an existing connection before applying the
     * new configuration.
     */
    void connect(const Credentials& credentials);

    /**
     * @brief Waits for successful IPv4 acquisition.
     *
     * @param timeout Maximum waiting time in milliseconds.
     *
     * @return true if an IP address was obtained.
     * @return false on connection failure or timeout.
     *
     * Does not start WiFi.
     */
    [[nodiscard]]
    bool waitForIP(unsigned timeout = 30000);

    /**
     * @brief Connects using the current configuration and waits for IP.
     *
     * Calls abort() if the connection cannot be established.
     *
     * @param timeout Maximum waiting time in milliseconds.
     * @return Acquired IPv4 configuration.
     */
    [[nodiscard]]
    esp_netif_ip_info_t connectAndWaitIP(
        unsigned timeout = 30000
    );

    /**
     * @brief Connects with new credentials and waits for IP.
     *
     * Calls abort() if the connection cannot be established.
     *
     * @param credentials New WiFi credentials.
     * @param timeout Maximum waiting time in milliseconds.
     * @return Acquired IPv4 configuration.
     */
    [[nodiscard]]
    esp_netif_ip_info_t connectAndWaitIP(
        const Credentials& credentials,
        unsigned timeout = 30000
    );

    /**
     * @brief Stops WiFi without deinitializing the driver.
     *
     * Repeated calls are allowed.
     */
    void stop();

    /**
     * @brief Erases stored WiFi credentials.
     *
     * Stops WiFi before calling esp_wifi_restore().
     *
     * Does not automatically reconnect.
     */
    void clearCredentials();

    /**
     * @brief Returns the current manager status.
     *
     * Thread-safe and non-blocking.
     */
    [[nodiscard]]
    Status getStatus() const noexcept;

    /**
     * @brief Returns the STA IPv4 configuration.
     *
     * @return IP address, netmask and gateway.
     */
    [[nodiscard]]
    esp_netif_ip_info_t getIPInfo() const;

    /**
     * @brief Returns information about the connected AP.
     *
     * Should be called only when connected.
     */
    [[nodiscard]]
    wifi_ap_record_t getAPInfo() const;

protected:

    /**
     * @brief Handles WIFI_EVENT_STA_START.
     *
     * Default implementation starts the connection attempt.
     */
    virtual void onStaStart();

    /**
     * @brief Handles WIFI_EVENT_STA_DISCONNECTED.
     *
     * Retries up to MAX_RETRIES times.
     *
     * @param evt ESP-IDF disconnection information.
     */
    virtual void onStaDisconnected(
        const wifi_event_sta_disconnected_t& evt
    );

    /**
     * @brief Handles IP_EVENT_STA_GOT_IP.
     *
     * Resets the retry counter, persists pending credentials
     * and signals successful connection.
     *
     * @param evt Acquired IP information.
     */
    virtual void onGotIp(
        const ip_event_got_ip_t& evt
    );

private:

    /** Maximum additional connection attempts. */
    static constexpr int MAX_RETRIES = 3;

    /** EventGroup bit indicating successful IPv4 acquisition. */
    static constexpr EventBits_t BIT_CONNECTED = BIT0;

    /** EventGroup bit indicating exhausted connection attempts. */
    static constexpr EventBits_t BIT_FAILED = BIT1;

    /** Observable connection state. */
    std::atomic<Status> status{Status::NotStarted};

    /** Owned default STA network interface. */
    esp_netif_t* sta_netif = nullptr;

    /** Signals connection success or failure. */
    EventGroupHandle_t events = nullptr;

    /** Protects internal state shared with ESP-IDF callbacks. */
    SemaphoreHandle_t mutex = nullptr;

    /** Event handler registration handles. */
    esp_event_handler_instance_t hStaStart = nullptr;
    esp_event_handler_instance_t hStaDisconnected = nullptr;
    esp_event_handler_instance_t hGotIp = nullptr;

    /** True after successful begin(). */
    bool initialized = false;

    /** True while the WiFi driver is started. */
    bool wifiStarted = false;

    /** True while a deliberate stop is in progress. */
    bool stopping = false;

    /** Number of additional connection attempts already made. */
    int retry = 0;

    /**
     * @brief Indicates that new credentials are being tested.
     *
     * While true, the configuration is stored in RAM.
     */
    bool pendingCredentials = false;

    /**
     * @brief Previous known configuration.
     *
     * Used to restore the configuration if an explicit
     * connection attempt fails.
     */
    wifi_config_t previousConfig{};

    /**
     * @brief Indicates whether previousConfig is valid.
     */
    bool previousConfigValid = false;

    /**
     * @brief RAII helper for FreeRTOS mutex locking.
     */
    class Lock {
    public:
        explicit Lock(SemaphoreHandle_t mutex);
        ~Lock();

        Lock(const Lock&) = delete;
        Lock& operator=(const Lock&) = delete;

    private:
        SemaphoreHandle_t mutex_;
    };

    /**
     * @brief Starts WiFi while mutex is already held.
     */
    void startLocked();

    /**
     * @brief Stops WiFi while mutex is already held.
     */
    void stopLocked();

    /**
     * @brief Restores the previous configuration in RAM.
     */
    void restorePreviousConfigLocked();

    /**
     * @brief Persists successfully tested credentials.
     */
    void commitCredentialsLocked();

    /**
     * @brief Unregisters all event handlers.
     */
    void unregisterHandlers();

    /**
     * @brief Static ESP-IDF event dispatcher.
     *
     * Routes events to virtual instance methods.
     */
    static void eventHandler(
        void* arg,
        esp_event_base_t base,
        int32_t id,
        void* data
    );
};
