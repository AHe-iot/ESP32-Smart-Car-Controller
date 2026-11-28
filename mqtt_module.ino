// ============================================================
//  MQTT IoT Module — added by Hu He (二次开发)
//  ------------------------------------------------------------
//  1. 遥测上行：每 2s 上报距离 / 电量 / 信号 / 运行模式
//  2. 指令下行：订阅控制主题，支持 F B L R S / AUTO / STOP
//  3. 连接治理：非阻塞重连 + LWT 遗嘱消息，断网自动恢复
//  依赖库：PubSubClient（Arduino 库管理器安装）
//  说明：仅在 Station 模式（接入家庭 WiFi）时启用，AP 模式下静默
// ============================================================
#include <PubSubClient.h>

WiFiClient espClient;
PubSubClient mqtt(espClient);

// ---------------- MQTT 配置 ----------------
const char* MQTT_HOST = "broker.emqx.io";
const uint16_t MQTT_PORT = 1883;
const char* MQTT_CLIENT_ID = "esp32-car-ahe";
const char* TOPIC_TELEMETRY = "esp32car/telemetry";
const char* TOPIC_CMD       = "esp32car/cmd";
const char* TOPIC_STATUS    = "esp32car/status";

const unsigned long MQTT_TELEMETRY_GAP = 2000;  // 遥测周期
const unsigned long MQTT_RECONNECT_GAP = 3000;  // 重连间隔
unsigned long lastMqttTelemetry = 0;
unsigned long lastReconnectAttempt = 0;

// 当前运行模式（供遥测字段使用）
const char* modeName() {
  if (autoPilot) return "autopilot";
  if (patternRunning) return "pattern";
  if (motorsRunning) return "manual";
  return "idle";
}

// ---------------- 遥测上行（手动拼 JSON，避免额外依赖） ----------------
void publishTelemetry() {
  String payload = "{";
  payload += "\"dist\":" + String(getDistance()) + ",";
  payload += "\"bat\":" + String(getBatteryPercent()) + ",";
  payload += "\"rssi\":" + String(WiFi.RSSI()) + ",";
  payload += "\"mode\":\"" + String(modeName()) + "\"";
  payload += "}";
  if (!mqtt.publish(TOPIC_TELEMETRY, payload.c_str())) {
    Serial.println("MQTT telemetry publish failed");
  }
}

// ---------------- 指令下行回调 ----------------
void handleMqttCmd(char* topic, byte* payload, unsigned int length) {
  if (String(topic) != TOPIC_CMD) return;

  String cmd;
  for (unsigned int i = 0; i < length; i++) cmd += (char)payload[i];
  cmd.trim();
  cmd.toUpperCase();
  Serial.println("MQTT cmd: " + cmd);

  if (cmd == "STOP" || cmd == "S") {
    if (autoPilot) autoPilot = false;
    if (patternRunning) stopPattern();
    stopMotors();
    mqtt.publish(TOPIC_STATUS, "stopped");
  } else if (cmd == "AUTO") {
    autoPilot = !autoPilot;
    if (autoPilot) stopPattern();
    lastCmdMs = millis();
    mqtt.publish(TOPIC_STATUS, autoPilot ? "autopilot-on" : "autopilot-off");
  } else if (cmd == "F" || cmd == "B" || cmd == "L" || cmd == "R") {
    if (autoPilot || patternRunning) {
      mqtt.publish(TOPIC_STATUS, "busy");
      return;
    }
    bool ok = driveCar(cmd.charAt(0));
    mqtt.publish(TOPIC_STATUS, ok ? "ok" : "obstacle");
  } else {
    mqtt.publish(TOPIC_STATUS, "unknown-cmd");
  }
}

// ---------------- 连接（含 LWT 遗嘱） ----------------
bool mqttConnect() {
  Serial.println("Connecting MQTT broker...");
  // LWT：异常掉线时 broker 自动在 status 主题写入 offline
  bool ok = mqtt.connect(MQTT_CLIENT_ID, TOPIC_STATUS, 1, true, "offline");
  if (ok) {
    Serial.println("MQTT connected");
    mqtt.subscribe(TOPIC_CMD, 1);          // QoS1 订阅控制指令
    mqtt.publish(TOPIC_STATUS, "online", true);
  } else {
    Serial.print("MQTT connect failed, state=");
    Serial.println(mqtt.state());
  }
  return ok;
}

// ---------------- 生命周期入口 ----------------
void mqttBegin() {
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(handleMqttCmd);
  mqtt.setBufferSize(512);
}

void mqttLoop() {
  if (WiFi.status() != WL_CONNECTED) return;   // 仅 Station 模式工作

  if (!mqtt.connected()) {
    if (millis() - lastReconnectAttempt > MQTT_RECONNECT_GAP) {
      lastReconnectAttempt = millis();
      mqttConnect();
    }
    return;
  }

  mqtt.loop();
  if (millis() - lastMqttTelemetry > MQTT_TELEMETRY_GAP) {
    lastMqttTelemetry = millis();
    publishTelemetry();
  }
}
