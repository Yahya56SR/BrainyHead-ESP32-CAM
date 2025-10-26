#include <Arduino.h>
#include <WiFi.h>
#include <WebSocketsClient.h>
#include <ArduinoJson.h>
#include "esp_camera.h"
#include "base64.h"

// ==== WiFi & Server ====
const char *WS_HOST = "curiously-assured-eft.ngrok-free.app"; // your server
const int WS_PORT = 443;                                      // using 443 for secure WebSocket
const char *WS_PATH = "/ws/brain";

// ==== UART to Node32s ====
HardwareSerial &uart = Serial2;
#define UART_BAUD 230400

// ==== Camera pins (AI Thinker) ====
#define PWDN_GPIO_NUM GPIO_NUM_32
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM GPIO_NUM_0
#define SIOD_GPIO_NUM GPIO_NUM_26
#define SIOC_GPIO_NUM GPIO_NUM_27
#define Y9_GPIO_NUM GPIO_NUM_35
#define Y8_GPIO_NUM GPIO_NUM_34
#define Y7_GPIO_NUM GPIO_NUM_39
#define Y6_GPIO_NUM GPIO_NUM_36
#define Y5_GPIO_NUM GPIO_NUM_21
#define Y4_GPIO_NUM GPIO_NUM_19
#define Y3_GPIO_NUM GPIO_NUM_18
#define Y2_GPIO_NUM GPIO_NUM_5
#define VSYNC_GPIO_NUM GPIO_NUM_25
#define HREF_GPIO_NUM GPIO_NUM_23
#define PCLK_GPIO_NUM GPIO_NUM_22

// ==== Audio ====
#define AUDIO_PIN GPIO_NUM_4       // MAX9814 OUT → GPIO4 (ADC2, not ideal but usable with analogRead)
#define AUDIO_SAMPLES 400 // ~50ms at 8kHz

WebSocketsClient ws;

// ---- Camera init ----
bool initCamera()
{
    camera_config_t config;
    config.ledc_channel = LEDC_CHANNEL_0;
    config.ledc_timer = LEDC_TIMER_0;
    config.pin_d0 = Y2_GPIO_NUM;
    config.pin_d1 = Y3_GPIO_NUM;
    config.pin_d2 = Y4_GPIO_NUM;
    config.pin_d3 = Y5_GPIO_NUM;
    config.pin_d4 = Y6_GPIO_NUM;
    config.pin_d5 = Y7_GPIO_NUM;
    config.pin_d6 = Y8_GPIO_NUM;
    config.pin_d7 = Y9_GPIO_NUM;
    config.pin_xclk = XCLK_GPIO_NUM;
    config.pin_pclk = PCLK_GPIO_NUM;
    config.pin_vsync = VSYNC_GPIO_NUM;
    config.pin_href = HREF_GPIO_NUM;
    config.pin_sccb_sda = SIOD_GPIO_NUM;
    config.pin_sccb_scl = SIOC_GPIO_NUM;
    config.pin_pwdn = PWDN_GPIO_NUM;
    config.pin_reset = RESET_GPIO_NUM;
    config.xclk_freq_hz = 20000000;
    config.pixel_format = PIXFORMAT_JPEG;
    config.frame_size = FRAMESIZE_HD;
    config.jpeg_quality = 24;
    config.fb_count = 1;
    return (esp_camera_init(&config) == ESP_OK);
}

// ---- Capture frame ----
String captureFrameBase64()
{
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb)
        return "";
    String b64 = base64::encode(fb->buf, fb->len);
    esp_camera_fb_return(fb);
    return b64;
}

// ---- Capture audio (simple analogRead loop) ----
String captureAudioBase64()
{
    int16_t buf[AUDIO_SAMPLES];
    for (int i = 0; i < AUDIO_SAMPLES; i++)
    {
        int val = analogRead(AUDIO_PIN); // 0..4095
        buf[i] = (val - 2048) << 4;      // map to signed 16‑bit
        delayMicroseconds(125);          // ~8kHz
    }
    return base64::encode((uint8_t *)buf, sizeof(buf));
}

// ---- Send JSON ----
void sendPacket()
{
    String img = captureFrameBase64();
    String aud = captureAudioBase64();

    StaticJsonDocument<256> doc;
    doc["image"] = img;
    doc["audio"] = aud;

    String payload;
    serializeJson(doc, payload);
    ws.sendTXT(payload);
}

// ---- Handle incoming commands ----
void onMessage(uint8_t *payload, size_t length)
{
    StaticJsonDocument<1024> doc;
    if (deserializeJson(doc, payload, length))
        return;
    if (doc.containsKey("commands"))
    {
        for (JsonVariant v : doc["commands"].as<JsonArray>())
        {
            uart.println(v.as<const char *>()); // forward to Node32s
        }
    }
}

void setup()
{
    Serial.begin(230400);
    uart.begin(UART_BAUD, SERIAL_8N1, GPIO_NUM_3, GPIO_NUM_1);

    String ssid, password;
    while (true)
    {
        if (uart.available())
        {
            String cmd = uart.readStringUntil('\n');
            if (cmd.startsWith("use:"))
            {
                int commaPos = cmd.indexOf(',');
                if (commaPos > 4)
                { // "use:" + at least 1 char
                    ssid = cmd.substring(4, commaPos);
                    password = cmd.substring(commaPos + 1);
                    break;
                }
            }
        }
        delay(100);
    }

    WiFi.begin(ssid.c_str(), password.c_str());
    while (WiFi.status() != WL_CONNECTED)
        delay(500);

    if (!initCamera())
        Serial.println("Camera init failed!");

    ws.beginSSL(WS_HOST, WS_PORT, WS_PATH);
    ws.onEvent([](WStype_t type, uint8_t *payload, size_t length)
               {
  switch (type) {
    case WStype_CONNECTED:
      Serial.println("WebSocket connected");
      break;

    case WStype_TEXT:
      // Handle incoming JSON text
      onMessage(payload, length);
      break;

    case WStype_DISCONNECTED:
      Serial.println("WebSocket disconnected");
      break;

    default:
      break;
  } });
    ws.setReconnectInterval(2000);
}

unsigned long lastSend = 0;
void loop()
{
    ws.loop();
    if (millis() - lastSend > 200)
    { // ~5 fps
        sendPacket();
        lastSend = millis();
    }
}
