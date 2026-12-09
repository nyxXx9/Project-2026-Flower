#include <Wire.h>
#include <BH1750.h>
#include <ESP32Servo.h>

// --- Пины ---
#define SDA_PIN 8
#define SCL_PIN 9
#define SERVO_PIN 10  
#define LED_PIN   4     // Светодиод (GPIO 4 -> GND)
#define AUDIO_PIN 5     // Усилитель PAM8403 (канал R на GPIO 5)

// --- Пороги освещенности ---
BH1750 lightMeter;
const float LOW_LUX_THRESHOLD = 25.0;
const float HIGH_LUX_THRESHOLD = 100.0;

// --- Настройки сервопривода ---
Servo myServo;
const int CW_ANGLE = 110;    // Раскрыто (в темноте)
const int CCW_ANGLE = 0;     // Закрыто (на свету)
int currentAngle = 110;       
int targetAngle = 110;        
const unsigned long stepDelay = 50;    

unsigned long lastServoStepTime = 0;
unsigned long lastLuxReadTime = 0;

// --- Мелодия: Э. Григ, "В пещере горного короля" ---
const int melodyNotes[] = {
  494, 554, 587, 659, 740, 587, 740,
  698, 554, 698, 659, 523, 659,
  494, 554, 587, 659, 740, 587, 740, 988,
  880, 740, 587, 740, 880
};
const int noteDurations[] = {
  180, 180, 180, 180, 180, 180, 360,
  180, 180, 360, 180, 180, 360,
  180, 180, 180, 180, 180, 180, 180, 180,
  180, 180, 180, 180, 720
};
const int totalNotes = sizeof(melodyNotes) / sizeof(melodyNotes[0]);

int currentNote = 0;
unsigned long lastNoteTime = 0;
bool isPlaying = false;

// --- Настройки плавного света ---
const int LED_CHANNEL = 2;              // канал ШИМ (не пересекается со звуком)
const unsigned long LED_STEP_MS = 5;    // как часто меняется яркость
const int LED_STEP = 3;                 // на сколько меняется яркость

int ledBrightness = 0;
int ledDirection = 1;
unsigned long lastLedTime = 0;

void setupLed() {
  #if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcAttachChannel(LED_PIN, 5000, 8, LED_CHANNEL);
  #else
    ledcSetup(LED_CHANNEL, 5000, 8);
    ledcAttachPin(LED_PIN, LED_CHANNEL);
  #endif
}

void writeLed(int value) {
  #if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcWrite(LED_PIN, value);
  #else
    ledcWrite(LED_CHANNEL, value);
  #endif
}

// В движении: плавное мигание.
// Открыт: плавно разгорается и светит. Закрыт: плавно гаснет.
void updateLed(bool isMoving) {
  unsigned long now = millis();
  if (now - lastLedTime < LED_STEP_MS) return;
  lastLedTime = now;

  if (isMoving) {
    ledBrightness += ledDirection * LED_STEP;
    if (ledBrightness >= 255) {
      ledBrightness = 255;
      ledDirection = -1;
    } else if (ledBrightness <= 0) {
      ledBrightness = 0;
      ledDirection = 1;
    }
  } else if (targetAngle == CW_ANGLE) {
    ledBrightness = min(ledBrightness + LED_STEP, 255);
  } else {
    ledBrightness = max(ledBrightness - LED_STEP, 0);
  }

  writeLed(ledBrightness);
}

// --- Аппаратный ШИМ для громкого звука через PAM8403 ---
void setupAudio() {
  #if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcAttachChannel(AUDIO_PIN, 2000, 8, 4);
  #else
    ledcSetup(4, 2000, 8);
    ledcAttachPin(AUDIO_PIN, 4);
  #endif
}

void playTone(int freq) {
  #if ESP_ARDUINO_VERSION_MAJOR >= 3
    if (freq == 0) {
      ledcWrite(AUDIO_PIN, 0);
    } else {
      ledcWriteTone(AUDIO_PIN, freq);
      ledcWrite(AUDIO_PIN, 128); // Громкость (скважность 50%)
    }
  #else
    if (freq == 0) {
      ledcWrite(4, 0);
    } else {
      ledcWriteTone(4, freq);
      ledcWrite(4, 128); // Громкость (скважность 50%)
    }
  #endif
}

void updateMusicBox(bool shouldPlay) {
  if (!shouldPlay) {
    if (isPlaying) {
      playTone(0);
      isPlaying = false;
      currentNote = 0;
    }
    return;
  }

  unsigned long now = millis();
  if (!isPlaying) {
    isPlaying = true;
    currentNote = 0;
    lastNoteTime = now;
    playTone(melodyNotes[currentNote]);
  } else if (now - lastNoteTime >= noteDurations[currentNote]) {
    lastNoteTime = now;
    currentNote = (currentNote + 1) % totalNotes;
    playTone(melodyNotes[currentNote]);
  }
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  // 1. Светодиод
  setupLed();
  writeLed(0);

  // 2. Инициализация звука
  setupAudio();
  playTone(0);

  // 3. Датчик света BH1750 (автоопределение адреса 0x5C или 0x23)
  Wire.begin(SDA_PIN, SCL_PIN);
  if (!lightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE, 0x5C)) {
    lightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE, 0x23);
  }

  // 4. Сервопривод
  ESP32PWM::allocateTimer(0);
  myServo.setPeriodHertz(50);
  myServo.attach(SERVO_PIN, 500, 2400);
  myServo.write(currentAngle);
}

void loop() {
  unsigned long now = millis();

  // Опрос датчика света каждые 200 мс
  if (now - lastLuxReadTime >= 200) {
    lastLuxReadTime = now;
    float lux = lightMeter.readLightLevel();

    if (lux >= 0) {
      if (lux < LOW_LUX_THRESHOLD) {
        targetAngle = CW_ANGLE;   // Темно -> раскрываемся (110°)
      } else if (lux > HIGH_LUX_THRESHOLD) {
        targetAngle = CCW_ANGLE;  // Светло -> закрываемся (0°)
      }
    }
  }

  // Плавное движение сервопривода
  if (currentAngle != targetAngle) {
    if (now - lastServoStepTime >= stepDelay) {
      lastServoStepTime = now;

      if (currentAngle < targetAngle) {
        currentAngle++;
      } else {
        currentAngle--;
      }
      myServo.write(currentAngle);
    }
  }

  // Музыка и мигание — только пока цветок открывается или закрывается
  bool isMoving = (currentAngle != targetAngle);
  updateMusicBox(isMoving);
  updateLed(isMoving);
}
