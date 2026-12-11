#include "BluetoothA2DPSource.h"
#include "web_ui.h"
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_coexist.h>
#include <nvs_flash.h>
#include <string.h>

const char* WIFI_SSID = "USMsceure_2.4Ghz";
const char* WIFI_PASS = "USM2028@";

BluetoothA2DPSource a2dp_source;
WiFiServer server(80);

#define LED_PIN 2
#define RING_SIZE 4096
#define RING_MASK (RING_SIZE - 1)

uint8_t ring_buf[RING_SIZE];
volatile uint32_t write_idx = 0;
volatile uint32_t read_idx = 0;
String track_list = "";

bool on_ssid_discovered(const char* ssid, esp_bd_addr_t address, int rssi) {
    return (strcmp(ssid, "XB13") == 0);
}

int32_t get_data_frames(Frame *frame, int32_t frame_count) {
    static int16_t last_sample = 0;
    static bool repeat_half = false;

    for (int32_t i = 0; i < frame_count; i++) {
        if (!repeat_half) {
            uint32_t r = read_idx;
            if (r != write_idx) {
                uint8_t u = ring_buf[r & RING_MASK];
                read_idx = r + 1;
                last_sample = ((int16_t)u - 128) << 8;
            } else {
                last_sample = 0;
            }
        }
        repeat_half = !repeat_half;

        frame[i].channel1 = last_sample;
        frame[i].channel2 = last_sample;
    }
    return frame_count;
}

void handle_wifi_client() {
    WiFiClient client = server.available();
    if (!client) return;

    char req[96] = {0};
    size_t len = 0;
    unsigned long t0 = millis();
    while (client.connected() && (millis() - t0 < 200)) {
        if (client.available()) {
            char c = client.read();
            if (c == '\r' || c == '\n') break;
            if (len < sizeof(req) - 1) req[len++] = c;
        }
    }

    if (strncmp(req, "GET /style.css", 14) == 0) {
        client.print("HTTP/1.1 200 OK\r\nContent-Type: text/css\r\nConnection: close\r\n\r\n");
        client.print(FPSTR(STYLE_CSS));
    } else if (strncmp(req, "GET /tracks", 11) == 0) {
        client.print("HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\nConnection: close\r\n\r\n");
        client.print(track_list);
    } else if (strncmp(req, "GET / ", 6) == 0 || strncmp(req, "GET /index.html", 15) == 0) {
        client.print("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\n\r\n");
        client.print(FPSTR(INDEX_HTML));
    } else {
        int track = -1;
        char *p = strstr(req, "GET /");
        if (p) {
            p += 5;
            if (*p >= '0' && *p <= '9') track = atoi(p);
        }
        if (track >= 0) {
            read_idx = write_idx;
            Serial.printf("CMD:%d\n", track);
        }
        client.printf("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\nOK track=%d\n", track);
    }
    client.stop();
}

void setup() {
    pinMode(LED_PIN, OUTPUT);
    digitalWrite(LED_PIN, LOW);

    Serial.setRxBufferSize(4096);
    Serial.begin(460800);
    delay(500);

    nvs_flash_erase();
    nvs_flash_init();

    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(WIFI_PS_MIN_MODEM);
    esp_coex_preference_set(ESP_COEX_PREFER_BT);

    WiFi.begin(WIFI_SSID, WIFI_PASS);
    int tries = 0;
    while (WiFi.status() != WL_CONNECTED && tries < 20) {
        digitalWrite(LED_PIN, (millis() / 500) & 1);
        delay(500);
        tries++;
    }

    if (WiFi.status() == WL_CONNECTED) {
        Serial.printf("IP:%s\n", WiFi.localIP().toString().c_str());
    }

    server.begin();

    a2dp_source.set_auto_reconnect(false);
    a2dp_source.set_ssp_enabled(true);
    a2dp_source.set_ssid_callback(on_ssid_discovered);
    a2dp_source.set_data_callback_in_frames(get_data_frames);
    a2dp_source.set_volume(100);
    a2dp_source.start("XB13");
}

void loop() {
    static unsigned long last_beacon = 0;
    if (write_idx == 0 && (millis() - last_beacon > 2000)) {
        last_beacon = millis();
        if (WiFi.status() == WL_CONNECTED) {
            Serial.printf("IP:%s\n", WiFi.localIP().toString().c_str());
        }
    }

    handle_wifi_client();

    if (!a2dp_source.is_connected()) {
        digitalWrite(LED_PIN, (millis() / 500) & 1);
        return;
    }

    int avail = Serial.available();
    if (avail > 0) {
        // Before audio starts (write_idx == 0), check if PC sent "LIST:..." metadata line
        if (write_idx == 0 && Serial.peek() == 'L') {
            String line = Serial.readStringUntil('\n');
            if (line.startsWith("LIST:")) {
                track_list = line.substring(5);
                track_list.replace(";", "\n");
                return;
            }
        }

        digitalWrite(LED_PIN, (write_idx >> 11) & 1);
        while (avail-- > 0) {
            uint32_t w = write_idx;
            if ((w - read_idx) >= RING_SIZE) {
                break;
            }
            ring_buf[w & RING_MASK] = (uint8_t)Serial.read();
            write_idx = w + 1;
        }
    } else if (read_idx == write_idx) {
        digitalWrite(LED_PIN, HIGH);
    }
}
