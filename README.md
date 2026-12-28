# Bibliothèques ESP32

<p align="center">
  <img src="https://img.shields.io/badge/platform-ESP32--S3-blue" />
  <img src="https://img.shields.io/github/license/Marcussacapuces91/Librairie-ESP32" />
  <!-- <img src="https://img.shields.io/github/v/tag/Marcussacapuces91/Librairie-ESP32" /> -->
  <img src="https://img.shields.io/github/last-commit/Marcussacapuces91/Librairie-ESP32" />
</p>

Ensemble de composants C++ modernes et entièrement RAII destinés à simplifier le développement sur ESP32 (WiFi, synchronisation SNTP, affichage RGB).

### Bibliothèques disponibles

- [wifi-manager.h](https://github.com/Marcussacapuces91/Librairie-ESP32/blob/main/wifi-manager.h) — gestion WiFi et connexion automatique
- [time-manager.h](https://github.com/Marcussacapuces91/Librairie-ESP32/blob/main/time-manager.h) — synchronisation SNTP et fuseau horaire
- [adc-reader.h](https://github.com/Marcussacapuces91/Librairie-ESP32/blob/main/adc-reader.h) — lecture ADC calibrée sur GPIO ESP32
- [http-client.h](https://github.com/Marcussacapuces91/Librairie-ESP32/blob/main/http-client.h) — client HTTP GET simple et robuste
- [temp-sensor.h](https://github.com/Marcussacapuces91/Librairie-ESP32/blob/main/temp-sensor.h) — capteur de température interne ESP32
- [esp32-4848S040-driver.h](https://github.com/Marcussacapuces91/Librairie-ESP32/blob/main/esp32-4848S040-driver.h) — pilote d’écran RGB 480×480

---

## WiFi Manager

[**wifi-manager.h**](https://github.com/Marcussacapuces91/Librairie-ESP32/blob/main/wifi-manager.h) est un composant C++20 destiné à simplifier la gestion de la connectivité WiFi des microcontrôleurs ESP32 sous ESP-IDF 6.x.

Il encapsule les API natives d'ESP-IDF dans une classe orientée objet, selon le principe RAII (*Resource Acquisition Is Initialization*), afin de faciliter l'initialisation, la connexion, la supervision et la libération des ressources réseau.

Son architecture volontairement légère s'appuie directement sur la boucle événementielle d'ESP-IDF et les mécanismes de synchronisation FreeRTOS, sans introduire de tâche dédiée ni de machine à états complexe.

### Principales caractéristiques

- **Deux modes de connexion :**
  - **Automatique** : utilisation de la dernière configuration WiFi enregistrée en mémoire non volatile (NVS).
  - **Explicite** : connexion à partir d'un SSID, d'un mot de passe et d'un seuil minimal de sécurité fournis par l'application.
- **Persistance différée des identifiants** : les nouveaux paramètres sont initialement conservés en RAM, puis enregistrés en NVS uniquement après l'obtention d'une adresse IP.
- **Gestion événementielle** : traitement des événements WiFi et IP par des méthodes virtuelles, permettant de personnaliser le comportement par héritage.
- **Reconnexion automatique** : jusqu'à trois tentatives supplémentaires en cas de déconnexion, avant de signaler un échec.
- **Connexion synchrone ou asynchrone** : démarrage non bloquant et possibilité d'attendre l'acquisition d'une adresse IP avec un délai configurable.
- **Supervision de l'état** : consultation du statut de connexion et des informations réseau (adresse IP, passerelle, point d'accès).
- **Gestion RAII des ressources** : initialisation explicite et nettoyage automatique des ressources détenues par le composant.
- **Synchronisation FreeRTOS** : utilisation d'un `EventGroup` et d'un mutex pour coordonner les opérations et les événements.

### Philosophie de conception

WiFi Manager se concentre exclusivement sur la connectivité WiFi en mode Station (STA).

Les mécanismes de provisioning, tels que SmartConfig, sont volontairement exclus de son périmètre. Ils pourront être implémentés indépendamment et utiliser l'API de connexion explicite pour fournir de nouveaux identifiants.

L'objectif est de proposer une abstraction **simple, réutilisable et extensible**, sans réimplémenter les services déjà fournis par ESP-IDF.

### Exemple d’utilisation

```cpp
#include "wifi-manager.h"

#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"

extern "C" void app_main() {
    // Initialize NVS.
    esp_err_t err = nvs_flash_init();

    if (
        err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND
    ) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }

    ESP_ERROR_CHECK(err);

    // Initialize global network services.
    ESP_ERROR_CHECK(esp_netif_init());

    ESP_ERROR_CHECK(esp_event_loop_create_default());

    WifiManager wifi;

    wifi.begin();

    // Mode 1: use stored credentials.
    if (wifi.getStatus() == WifiManager::Status::Ready) {
        wifi.connect();

        if (wifi.waitForIP(10000)) {
            const auto ip = wifi.getIPInfo();

            ESP_LOGI( "APP", "Connected: " IPSTR, IP2STR(&ip.ip) );
        } else {
            ESP_LOGW( "APP", "Stored credentials failed" );

            // Mode 2: supply new credentials.
            const WifiManager::Credentials credentials{
                .ssid = "MonReseau",
                .password = "MonMotDePasse",
                .minAuthMode = WIFI_AUTH_WPA2_PSK
            };

            wifi.connect(credentials);

            if (wifi.waitForIP(30000)) {
                ESP_LOGI( "APP", "New credentials validated" );
            } else {
                ESP_LOGE( "APP", "Connection failed" );
            }
        }
    }

    // Continue application execution...
}
```

---

## Time Manager

[time-manager.h](https://github.com/Marcussacapuces91/Librairie-ESP32/blob/main/time-manager.h) est un contrôleur C++ RAII dédié à la synchronisation de l’heure via **SNTP** sur ESP32.  
Il encapsule les API ESP‑IDF et garantit que l’horloge système est correcte avant de lancer des services sensibles (TLS, planification, logs horodatés…).

### Fonctionnalités principales

- **RAII complet** : initialisation SNTP et ressources FreeRTOS dans le constructeur, libération dans le destructeur.  
- **Synchronisation bloquante** : `syncAndWait()` suspend la tâche jusqu’à réception d’une mise à jour NTP valide (ou `abort()` en cas de timeout).  
- **Thread-safe** : atomiques + sémaphore binaire pour gérer l’état et les signaux asynchrones.  
- **Callback intégré** : installation automatique du callback SNTP (`sntp_time_callback`).  
- **Compteur de synchronisations** : suivi du nombre de mises à jour NTP réussies.  
- **Gestion du fuseau horaire** : via une chaîne POSIX (`setTimezone()`), avec support DST.  
- **Formats ISO8601** : récupération de l’heure locale ou UTC sous forme normalisée.

### Exemple d’utilisation

```cpp
WifiManager wifi;
wifi.connectAndWaitIP();

TimeManager timeMgr("pool.ntp.org");
timeMgr.syncAndWait(30000);

ESP_LOGI("APP", "System time: %s", timeMgr.getLocal_ISO8601().c_str());
```

---

## ADC Reader

[adc-reader.h](https://github.com/Marcussacapuces91/Librairie-ESP32/blob/main/adc-reader.h) fournit un wrapper RAII pour lire des entrées analogiques sur les GPIO ESP32. La classe détermine automatiquement l’unité ADC et le canal associé au GPIO, configure le atténuateur et la largeur des données, puis applique un calibrage de type "curve fitting" pour obtenir une mesure exploitable et stable.

### Caractéristiques principales

- **Détection automatique** : conversion GPIO → unité ADC + canal via `adc_oneshot_io_to_channel()`.  
- **Calibrage intégré** : support des courbes de calibration ESP-IDF pour une lecture plus fiable.  
- **RAII complet** : allocation et libération des ressources ADC dans le constructeur/destructeur.  
- **Lecture simple** : `readRaw()` pour la valeur brute et `readVoltage()` pour la tension calculée.

### Exemple d’utilisation

```cpp
#include "adc-reader.h"

AdcReader<34> adc;  // GPIO 34

void setup() {
    Serial.begin(115200);
}

void loop() {
    Serial.printf("ADC raw: %d\n", adc.readRaw());
    Serial.printf("Voltage: %d mV\n", adc.readVoltage());
    delay(1000);
}
```

---

## HTTP Client

[http-client.h](https://github.com/Marcussacapuces91/Librairie-ESP32/blob/main/http-client.h) est un petit client HTTP RAII dédié aux requêtes GET sur ESP32. Il encapsule `esp_http_client` et fournit une API minimale pour exécuter une requête, lire la réponse et fermer proprement la session sans fuite de ressource.

### Caractéristiques principales

- **API minimale** : création du client avec une URL fixe et appel à `get()`.  
- **RAII complet** : nettoyage du handle HTTP dans le destructeur.  
- **Header d’autorisation** : ajout facile du champ `Authorization` via `setAuthorization()`.  
- **Lecture simple de réponse** : retourne le contenu sous forme de `std::string`.

### Exemple d’utilisation

```cpp
#include "http-client.h"

HttpClient client("https://example.com/api");
client.setAuthorization("Bearer token");

void setup() {
    Serial.begin(115200);
    std::string resp = client.get();
    Serial.println(resp.c_str());
}
```

---

## Temp Sensor

[temp-sensor.h](https://github.com/Marcussacapuces91/Librairie-ESP32/blob/main/temp-sensor.h) encapsule le capteur de température interne de l’ESP32. Il s’agit d’un wrapper C++ moderne qui initialise le driver, active les mesures, puis libère proprement les ressources lorsque l’objet est détruit.

### Caractéristiques principales

- **RAII complet** : installation et nettoyage automatique du capteur.  
- **Validation de configuration** : vérification des bornes de température via `static_assert`.  
- **Lecture simple** : méthode `read()` retournant la température en °C.  
- **Non-copiable** : l’instance possède un handle unique et exclusif.

### Exemple d’utilisation

```cpp
#include "temp-sensor.h"

TempSensor<> sensor;

void setup() {
    Serial.begin(115200);
}

void loop() {
    Serial.printf("Temp: %.2f C\n", sensor.read());
    delay(2000);
}
```

---

## Driver ESP32‑4848S040

[esp32-4848S040-driver.h](https://github.com/Marcussacapuces91/Librairie-ESP32/blob/main/esp32-4848S040-driver.h) est un pilote C++ moderne et entièrement RAII pour piloter un écran **480×480 S[...](...)**

Il encapsule :

- le bus de commandes SWSPI  
- la configuration complète du panneau RGB  
- l’initialisation ST7701  
- le contrôle du rétroéclairage via LEDC (ESP32 Arduino Core v3)  

Le pilote hérite de [`Arduino_RGB_Display`](https://github.com/moononournation/Arduino_GFX) et s’intègre naturellement dans l’écosystème **Arduino GFX**.

L’écran est opérationnel immédiatement après construction — aucun appel supplémentaire n’est requis.

### Exemple d’utilisation

```cpp
#include "esp32-4848S040-driver.h"

auto gfx = ESP32_4848S040_Driver();

void setup() {

    // --- Start I2C bus (only needed if a touch controller is used) ---
    // Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);

    // --- Draw a simple text screen ---
    gfx.fillScreen(RGB565_WHITE);
    gfx.setTextColor(RGB565_BLACK, RGB565_WHITE);
    gfx.setTextSize(2);
    gfx.setCursor(0, 0);
    gfx.print("Hello World");
}
```
