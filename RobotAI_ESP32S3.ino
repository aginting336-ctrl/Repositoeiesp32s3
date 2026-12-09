/*
  ROBOT AI - ESP32-S3 CAM N16R8 (OV2640)
  Firmware source v0.2.0

  Included now:
    - ESP32-S3 boot/status reporting
    - Wi-Fi connection (optional secrets.h)
    - Serial command interface
    - Differential tracked-drive control for a dual H-bridge driver
    - Motor timeout fail-safe
    - Simple status display in Serial Monitor

  IMPORTANT HARDWARE NOTES:
    - Motor driver default profile is L298N, but ALL motor pins default to -1.
      Set the pins only after checking the exact board pinout and wiring.
    - Camera, OLED, INMP441 and MAX98357A are not enabled in this version.
      Their pins must be mapped first to avoid camera/USB/PSRAM conflicts.
    - This sketch intentionally does not guess the board-specific OV2640 pin map.
    - Never connect motors directly to ESP32 GPIO.
    - Do not power the board from a bare 18650 cell at 3V3.
*/

#include <Arduino.h>
#include <WiFi.h>

// Optional: copy secrets.example.h to secrets.h and enter home Wi-Fi credentials.
#if __has_include("secrets.h")
  #include "secrets.h"
#else
  #define WIFI_SSID ""
  #define WIFI_PASSWORD ""
#endif

// ---------------- ROBOT SETTINGS ----------------
static const char *ROBOT_NAME = "Robot AI";
static const char *FW_VERSION = "0.2.0";

// Change to true only after assigning and checking every motor pin below.
#define MOTOR_ENABLED false

// Driver profile: L298N-compatible dual H-bridge.
// Set all six pins to valid, verified free GPIOs before enabling motors.
#define MOTOR_ENA  (-1)
#define MOTOR_IN1  (-1)
#define MOTOR_IN2  (-1)
#define MOTOR_ENB  (-1)
#define MOTOR_IN3  (-1)
#define MOTOR_IN4  (-1)

// Maximum PWM duty (0..255). Start low during first bench test.
static const uint8_t DEFAULT_SPEED = 120;

// Stop motors if a movement command is not refreshed within this period.
static const uint32_t MOTOR_TIMEOUT_MS = 1200;

// ---------------- INTERNAL STATE ----------------
enum Motion : uint8_t { STOPPED, FORWARD, BACKWARD, TURN_LEFT, TURN_RIGHT };
Motion currentMotion = STOPPED;
uint8_t driveSpeed = DEFAULT_SPEED;
uint32_t lastMotionCommandMs = 0;
String inputLine;

// ---------------- MOTOR CONTROL ----------------
bool motorPinsConfigured() {
  return MOTOR_ENA >= 0 && MOTOR_IN1 >= 0 && MOTOR_IN2 >= 0 &&
         MOTOR_ENB >= 0 && MOTOR_IN3 >= 0 && MOTOR_IN4 >= 0;
}

void setOneMotor(int enPin, int inA, int inB, int speedValue) {
  if (speedValue > 0) {
    digitalWrite(inA, HIGH);
    digitalWrite(inB, LOW);
  } else if (speedValue < 0) {
    digitalWrite(inA, LOW);
    digitalWrite(inB, HIGH);
  } else {
    digitalWrite(inA, LOW);
    digitalWrite(inB, LOW);
  }
  ledcWrite(enPin, (uint32_t)abs(speedValue));
}

void stopMotors() {
  currentMotion = STOPPED;
  if (!MOTOR_ENABLED || !motorPinsConfigured()) return;
  setOneMotor(MOTOR_ENA, MOTOR_IN1, MOTOR_IN2, 0);
  setOneMotor(MOTOR_ENB, MOTOR_IN3, MOTOR_IN4, 0);
}

void drive(int left, int right, Motion motion) {
  currentMotion = motion;
  lastMotionCommandMs = millis();

  if (!MOTOR_ENABLED || !motorPinsConfigured()) {
    Serial.println("[MOTOR] Belum aktif: periksa pin dan MOTOR_ENABLED.");
    return;
  }

  left = constrain(left, -255, 255);
  right = constrain(right, -255, 255);
  setOneMotor(MOTOR_ENA, MOTOR_IN1, MOTOR_IN2, left);
  setOneMotor(MOTOR_ENB, MOTOR_IN3, MOTOR_IN4, right);
}

void setupMotors() {
  if (!MOTOR_ENABLED) {
    Serial.println("[MOTOR] Dinonaktifkan untuk keamanan. Atur pin setelah diverifikasi.");
    return;
  }
  if (!motorPinsConfigured()) {
    Serial.println("[MOTOR] ERROR: pin belum lengkap. Motor tetap nonaktif.");
    return;
  }

  pinMode(MOTOR_IN1, OUTPUT); pinMode(MOTOR_IN2, OUTPUT);
  pinMode(MOTOR_IN3, OUTPUT); pinMode(MOTOR_IN4, OUTPUT);

  // ESP32 Arduino Core 3.x LEDC API: attach PWM to the EN pins.
  const bool aOk = ledcAttach(MOTOR_ENA, 1000, 8);
  const bool bOk = ledcAttach(MOTOR_ENB, 1000, 8);
  if (!aOk || !bOk) {
    Serial.println("[MOTOR] Gagal menyiapkan PWM; motor tidak dijalankan.");
    return;
  }
  stopMotors();
  Serial.println("[MOTOR] Driver siap.");
}

// ---------------- WI-FI ----------------
void connectWiFi() {
  if (strlen(WIFI_SSID) == 0) {
    Serial.println("[WiFi] SSID belum diisi. Lewati koneksi Wi-Fi.");
    return;
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("[WiFi] Menghubungkan");

  const uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
    delay(300);
    Serial.print('.');
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("[WiFi] Terhubung. IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("[WiFi] Belum terhubung. Periksa nama dan password Wi-Fi.");
  }
}

// ---------------- COMMAND INTERFACE ----------------
void printHelp() {
  Serial.println();
  Serial.println("Perintah Robot AI (Serial Monitor, 115200 baud):");
  Serial.println("  F = maju       B = mundur");
  Serial.println("  L = belok kiri R = belok kanan");
  Serial.println("  S = berhenti");
  Serial.println("  + / - = tambah/kurangi kecepatan");
  Serial.println("  ? = bantuan    I = info");
  Serial.println("Catatan: motor tetap nonaktif sampai pin diverifikasi dan MOTOR_ENABLED=true.");
  Serial.println();
}

void printInfo() {
  Serial.printf("%s firmware %s\n", ROBOT_NAME, FW_VERSION);
  Serial.printf("Chip: %s | CPU: %u MHz\n", ESP.getChipModel(), ESP.getCpuFreqMHz());
  Serial.printf("Flash: %u MB | PSRAM: %u bytes\n",
                ESP.getFlashChipSize() / (1024 * 1024), ESP.getPsramSize());
  Serial.printf("Wi-Fi: %s\n", WiFi.status() == WL_CONNECTED ? "terhubung" : "tidak terhubung");
  Serial.printf("Kecepatan: %u/255\n", driveSpeed);
  Serial.printf("Motor enabled: %s\n", MOTOR_ENABLED ? "true" : "false");
}

void handleCommand(char c) {
  switch (toupper((unsigned char)c)) {
    case 'F': drive(driveSpeed, driveSpeed, FORWARD); Serial.println("[CMD] Maju"); break;
    case 'B': drive(-driveSpeed, -driveSpeed, BACKWARD); Serial.println("[CMD] Mundur"); break;
    case 'L': drive(-driveSpeed, driveSpeed, TURN_LEFT); Serial.println("[CMD] Kiri"); break;
    case 'R': drive(driveSpeed, -driveSpeed, TURN_RIGHT); Serial.println("[CMD] Kanan"); break;
    case 'S': stopMotors(); Serial.println("[CMD] Berhenti"); break;
    case '+': driveSpeed = min(255, driveSpeed + 15); Serial.printf("[SPEED] %u\n", driveSpeed); break;
    case '-': driveSpeed = max(0, driveSpeed - 15); Serial.printf("[SPEED] %u\n", driveSpeed); break;
    case '?': printHelp(); break;
    case 'I': printInfo(); break;
    case '\r': case '\n': case ' ': break;
    default: Serial.printf("[CMD] Tidak dikenal: %c\n", c); break;
  }
}

void setup() {
  Serial.begin(115200);
  delay(800);

  Serial.println("\n==================================");
  Serial.printf("%s - firmware %s\n", ROBOT_NAME, FW_VERSION);
  Serial.println("Target: ESP32-S3 CAM N16R8 / OV2640");
  Serial.println("==================================");

  printInfo();
  setupMotors();
  connectWiFi();
  printHelp();
  Serial.println("[BOOT] Firmware dasar siap.");
}

void loop() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    handleCommand(c);
  }

  // Fail-safe: automatically stop if movement command times out.
  if (currentMotion != STOPPED && millis() - lastMotionCommandMs > MOTOR_TIMEOUT_MS) {
    stopMotors();
    Serial.println("[SAFETY] Timeout gerakan: motor dihentikan.");
  }

  delay(5);
}
