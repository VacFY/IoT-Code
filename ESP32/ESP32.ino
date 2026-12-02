// ============================================================
// VacTy — Monitor de temperatura de vacunas (ESP32 WROVER + DHT22)
//
// Mide cada 2 s y publica por MQTT el mismo JSON de siempre:
//   {"contenedor":"PER-123","temperatura":5.20,"humedad":40.00}
// Si el DHT22 falla, envía null (JSON válido) y el backend abre la
// alerta INVALID_READING. Las alertas las decide el backend.
//
// Sin wifi o sin broker NO se bloquea: sigue leyendo y reintenta
// la conexión cada 10 s.
//
// Credenciales: copia secrets.example.h como secrets.h (no se sube a git).
// No usar GPIO16/17: los ocupa la PSRAM del módulo WROVER.
// ============================================================

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <DHT.h>
#include "lwip/dns.h"

// Copia este archivo como "secrets.h" en la misma carpeta y completa los datos.
// secrets.h está en .gitignore: NUNCA lo subas a GitHub.
#pragma once

// ---- WiFi ----
#define WIFI1_SSID     "Iphone de Mayck"
#define WIFI1_PASSWORD "12345678"
#define WIFI2_SSID     "Carlos"
#define WIFI2_PASSWORD "12345678"
#define WIFI3_SSID     "Sergio"
#define WIFI3_PASSWORD "12345678"

// ---- Broker MQTT ----
// Local (Mosquitto en tu laptop): IP de la laptop, puerto 1883, sin TLS.
// Nube (p. ej. HiveMQ Cloud / EMQX / Mosquitto en un servidor): host público, puerto 8883, TLS = 1.
#define MQTT_HOST     "y11be1f3.ala.us-east-1.emqxsl.com"
#define MQTT_PORT     8883
#define MQTT_USE_TLS  1
#define MQTT_USER     "esp32-001"
#define MQTT_PASS     "@VacTy@123@"

// Certificado raíz (PEM) del broker si usas TLS. Vacío = no se verifica (solo pruebas).
static const char MQTT_CA_CERT[] = R"EOF(
-----BEGIN CERTIFICATE-----
MIIDjjCCAnagAwIBAgIQAzrx5qcRqaC7KGSxHQn65TANBgkqhkiG9w0BAQsFADBh
MQswCQYDVQQGEwJVUzEVMBMGA1UEChMMRGlnaUNlcnQgSW5jMRkwFwYDVQQLExB3
d3cuZGlnaWNlcnQuY29tMSAwHgYDVQQDExdEaWdpQ2VydCBHbG9iYWwgUm9vdCBH
MjAeFw0xMzA4MDExMjAwMDBaFw0zODAxMTUxMjAwMDBaMGExCzAJBgNVBAYTAlVT
MRUwEwYDVQQKEwxEaWdpQ2VydCBJbmMxGTAXBgNVBAsTEHd3dy5kaWdpY2VydC5j
b20xIDAeBgNVBAMTF0RpZ2lDZXJ0IEdsb2JhbCBSb290IEcyMIIBIjANBgkqhkiG
9w0BAQEFAAOCAQ8AMIIBCgKCAQEAuzfNNNx7a8myaJCtSnX/RrohCgiN9RlUyfuI
2/Ou8jqJkTx65qsGGmvPrC3oXgkkRLpimn7Wo6h+4FR1IAWsULecYxpsMNzaHxmx
1x7e/dfgy5SDN67sH0NO3Xss0r0upS/kqbitOtSZpLYl6ZtrAGCSYP9PIUkY92eQ
q2EGnI/yuum06ZIya7XzV+hdG82MHauVBJVJ8zUtluNJbd134/tJS7SsVQepj5Wz
tCO7TG1F8PapspUwtP1MVYwnSlcUfIKdzXOS0xZKBgyMUNGPHgm+F6HmIcr9g+UQ
vIOlCsRnKPZzFBQ9RnbDhxSJITRNrw9FDKZJobq7nMWxM4MphQIDAQABo0IwQDAP
BgNVHRMBAf8EBTADAQH/MA4GA1UdDwEB/wQEAwIBhjAdBgNVHQ4EFgQUTiJUIBiV
5uNu5g/6+rkS7QYXjzkwDQYJKoZIhvcNAQELBQADggEBAGBnKJRvDkhj6zHd6mcY
1Yl9PMWLSn/pvtsrF9+wX3N3KjITOYFnQoQj8kVnNeyIv/iPsGEMNKSuIEyExtv4
NeF22d+mQrvHRAiGfzZ0JFrabA0UWTW98kndth/Jsw1HKj2ZL7tcu7XUIOGZX1NG
Fdtom/DzMNU+MeKNhJ7jitralj41E6Vf8PlwUHBHQRFXGU7Aj64GxJUTFy8bJZ91
8rGOmaFvE7FBcf6IKshPECBV1/MUReXgRPTqh5Uykw7+U0b6LJ3/iyK5S9kJRaTe
pLiaWN0bfVKfjllDiIGknibVb63dDcY3fe0Dkhvld1927jyNxF1WW6LZZm6zNTfl
MrY=
-----END CERTIFICATE-----
)EOF";

// ---------------- Configuración ----------------
#define DHT_PIN 4
#define DHT_TYPE DHT22

// ID del contenedor (termo), con formato "PER-123": letras, guion y 3 números.
// NO cambia entre reinicios: los números salen de la MAC de fábrica del chip, que es única
// y no se borra ni al volver a cargar el firmware. Ese ID es el que se registra en el backend
// (POST /api/v1/containers) y el que la enfermera usa para vincular el termo.
// Para fijar uno a mano (p. ej. si dos equipos coinciden), descomenta CONTENEDOR_FIJO.
#define CONTENEDOR_PREFIJO "PER"
// #define CONTENEDOR_FIJO "PER-123"

char CONTENEDOR[33];           // código del contenedor (debe coincidir en el backend)
const char* MQTT_TOPIC = "iot/telemetry";

const unsigned long READ_INTERVAL_MS      = 2000;   // el DHT22 no debe leerse más rápido
const unsigned long WIFI_RETRY_MS         = 10000;
const unsigned long MQTT_RETRY_MS         = 10000;
const unsigned long SERIAL_BAUD           = 115200;

// ---------------- Objetos ----------------
DHT dht(DHT_PIN, DHT_TYPE);

#if MQTT_USE_TLS
WiFiClientSecure netClient;
#else
WiFiClient netClient;
#endif
PubSubClient mqttClient(netClient);

String clientId;
unsigned long lastReadAt = 0;
unsigned long lastWifiAttemptAt = 0;
unsigned long lastMqttAttemptAt = 0;
bool wifiWasConnected = false;

struct RedWifi { const char* ssid; const char* pass; };
const RedWifi REDES[] = {
  {WIFI1_SSID, WIFI1_PASSWORD},
  {WIFI2_SSID, WIFI2_PASSWORD},
  {WIFI3_SSID, WIFI3_PASSWORD},
};
const int NUM_REDES = sizeof(REDES) / sizeof(REDES[0]);
int redActual = -1;   // -1 = todavía no se intentó ninguna

// ---------------- WiFi (sin bloquear) ----------------
void maintainWiFi() {
  if (WiFi.status() == WL_CONNECTED) {
    if (!wifiWasConnected) {
      wifiWasConnected = true;
      Serial.print("WiFi conectado a ");
      Serial.print(WiFi.SSID());
      Serial.print(". IP: ");
      Serial.println(WiFi.localIP());

      // Forzar DNS públicos (el DNS de algunas redes devuelve una IP incorrecta del broker)
      ip_addr_t dns1, dns2;
      IP_ADDR4(&dns1, 8, 8, 8, 8);
      IP_ADDR4(&dns2, 1, 1, 1, 1);
      dns_setserver(0, &dns1);
      dns_setserver(1, &dns2);
    }
    return;
  }

  unsigned long now = millis();

  if (wifiWasConnected) {
    wifiWasConnected = false;
    lastWifiAttemptAt = now;   // da 10 s a la reconexión automática con la misma red
    Serial.println("WiFi desconectado. Sigo midiendo sin conexión.");
    return;
  }

  if (lastWifiAttemptAt != 0 && now - lastWifiAttemptAt < WIFI_RETRY_MS) return;
  lastWifiAttemptAt = now;

  redActual = (redActual + 1) % NUM_REDES;   // 0 → 1 → 2 → 0 ...

  Serial.print("Intentando WiFi ");
  Serial.print(redActual + 1);
  Serial.print("/");
  Serial.print(NUM_REDES);
  Serial.print(": ");
  Serial.println(REDES[redActual].ssid);

  WiFi.disconnect();
  WiFi.begin(REDES[redActual].ssid, REDES[redActual].pass);
}

// ---------------- MQTT (sin bloquear) ----------------
void maintainMqtt() {
  if (WiFi.status() != WL_CONNECTED) return;

  if (mqttClient.connected()) {
    mqttClient.loop();
    return;
  }

  unsigned long now = millis();
  if (lastMqttAttemptAt != 0 && now - lastMqttAttemptAt < MQTT_RETRY_MS) return;
  lastMqttAttemptAt = now;

  Serial.print("Conectando a MQTT ");
  Serial.print(MQTT_HOST);
  Serial.print(":");
  Serial.print(MQTT_PORT);
  Serial.print(" ... ");

  bool ok;
  if (strlen(MQTT_USER) > 0) {
    ok = mqttClient.connect(clientId.c_str(), MQTT_USER, MQTT_PASS);
  } else {
    ok = mqttClient.connect(clientId.c_str());
  }

  if (ok) {
    Serial.println("CONECTADO");
  } else {
    Serial.print("ERROR (estado ");
    Serial.print(mqttClient.state());
    Serial.println("). Reintento en 10 s.");

    //-----------------------------------------------------------------------------------

#if MQTT_USE_TLS
    char tlsErr[128] = {0};
    int tlsCode = netClient.lastError(tlsErr, sizeof(tlsErr));
    Serial.printf("TLS lastError %d: %s\n", tlsCode, tlsErr);
#endif

    IPAddress brokerIp;
    if (WiFi.hostByName(MQTT_HOST, brokerIp)) {
      Serial.printf("DNS OK: %s\n", brokerIp.toString().c_str());
    } else {
      Serial.println("DNS FALLA: no se pudo resolver el broker");
    }

    //-----------------------------------------------------------------------------------

  }
}

// ---------------- Lectura y publicación ----------------
String toJsonNumber(float value) {
  if (isnan(value)) return "null";   // "nan" no es JSON válido
  return String(value, 2);
}

void readAndPublish() {
  float temperatura = dht.readTemperature();
  float humedad = dht.readHumidity();

  Serial.println("--------------------------------");
  if (isnan(temperatura) || isnan(humedad)) {
    Serial.println("DHT22: ERROR DE LECTURA");
  } else {
    Serial.print("Temperatura: ");
    Serial.print(temperatura);
    Serial.println(" °C");
    Serial.print("Humedad:     ");
    Serial.print(humedad);
    Serial.println(" %");
  }

  String payload = "{";
  payload += "\"contenedor\":\"";
  payload += CONTENEDOR;
  payload += "\",";
  payload += "\"temperatura\":";
  payload += toJsonNumber(temperatura);
  payload += ",";
  payload += "\"humedad\":";
  payload += toJsonNumber(humedad);
  payload += "}";

  if (mqttClient.connected()) {
    bool sent = mqttClient.publish(MQTT_TOPIC, payload.c_str());
    Serial.print(sent ? "MQTT -> " : "MQTT (falló) -> ");
    Serial.println(payload);
  } else {
    Serial.print("Sin conexión, no se publica: ");
    Serial.println(payload);
  }
}

// ID estable del contenedor: no usa números al azar, así que es el mismo en cada arranque.
void calcularIdContenedor() {
#ifdef CONTENEDOR_FIJO
  strncpy(CONTENEDOR, CONTENEDOR_FIJO, sizeof(CONTENEDOR) - 1);
  CONTENEDOR[sizeof(CONTENEDOR) - 1] = '\0';
#else
  uint64_t mac = ESP.getEfuseMac();   // MAC de fábrica: única por chip y nunca cambia
  uint32_t hash = 2166136261u;         // FNV-1a sobre los 6 bytes, para repartir los números
  for (int i = 0; i < 6; i++) {
    hash ^= (uint8_t)(mac >> (8 * i));
    hash *= 16777619u;
  }
  snprintf(CONTENEDOR, sizeof(CONTENEDOR), "%s-%03u", CONTENEDOR_PREFIJO, (unsigned)(hash % 1000));
#endif
}

// ---------------- Setup / Loop ----------------
void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(200);

  Serial.println();
  Serial.println("=========================================================");
  Serial.println("   Desarrollo Agile de Productos de Software - Grupo 1   ");
  Serial.println("       VacTy Intelligence - Contenedor de vacunas        ");
  Serial.println("=========================================================");

  dht.begin();

  WiFi.mode(WIFI_STA);
  calcularIdContenedor();
  Serial.print("ID contenedor: ");
  Serial.println(CONTENEDOR);
  WiFi.setAutoReconnect(true);

  // clientId único: dos equipos con el mismo id se desconectan entre sí
  String mac = WiFi.macAddress();
  mac.replace(":", "");
  clientId = "vacty-esp32-" + mac;

#if MQTT_USE_TLS
  if (strlen(MQTT_CA_CERT) > 0) {
    netClient.setCACert(MQTT_CA_CERT);
  } else {
    // Solo para pruebas: cifra la conexión pero no verifica el certificado del broker
    netClient.setInsecure();
  }
#endif

  mqttClient.setServer(MQTT_HOST, MQTT_PORT);
  mqttClient.setBufferSize(512);
  mqttClient.setSocketTimeout(5);

  maintainWiFi();
}

void loop() {
  maintainWiFi();
  maintainMqtt();

  unsigned long now = millis();
  if (now - lastReadAt >= READ_INTERVAL_MS) {
    lastReadAt = now;
    readAndPublish();
  }
}
