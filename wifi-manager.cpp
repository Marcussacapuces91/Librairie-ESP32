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
