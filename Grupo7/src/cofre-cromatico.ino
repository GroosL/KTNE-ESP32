#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <math.h>
#include <string.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <SparkFun_APDS9960.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

// =====================================================
// DEFINICOES DE REDE E MQTT (RFC 001 - Grupo 7)
// =====================================================

#define MODULO_ID   "7"
#define MODULO_NUM  7

constexpr unsigned long TEMPO_DICA_MS = 20000;

const char* WIFI_SSID     = "iot2022";
const char* WIFI_PASSWORD = "S3nhab0@";
const char* MQTT_BROKER   = "192.168.2.100";
const int   MQTT_PORT     = 1883;

WiFiClient espClient;
PubSubClient client(espClient);

// Variáveis de estado global sincronizadas pela Central
char serialBomba[16]  = "";
int  tempoRestante    = 0;
bool jogoRodando      = true;
bool minhaVez         = false; // So libera entradas apos a Central informar o turno
bool jaResolvido      = false;

// Estado do cálculo da regra via serial e modo stand-alone
bool serialRecebido = false;
bool regraCalculada = false;
bool modoStandalone = false;

// Variaveis para deteccao e exibicao de dicas recebidas
bool temDicaNova           = false;
bool temDicaAtiva          = false;
unsigned long inicioDicaMs = 0;
int  grupoOrigemDica       = 0;
char conteudoDica[64]      = "";

// =====================================================
// PINOS DA TTGO T-DISPLAY ORIGINAL (ESP32)
// =====================================================

constexpr uint8_t BTN_A_PIN = 0;   // Botao esquerdo (pull-up interno)
constexpr uint8_t BTN_B_PIN = 35;  // Botao direito (pull-up fisico na placa)

// Pinos internos do display ST7789 (135x240)
constexpr int8_t TFT_MOSI_PIN = 19;
constexpr int8_t TFT_SCLK_PIN = 18;
constexpr int8_t TFT_CS_PIN   = 5;
constexpr int8_t TFT_DC_PIN   = 16;
constexpr int8_t TFT_RST_PIN  = 23;
constexpr int8_t TFT_BL_PIN   = 4;

// Barramento I2C do sensor APDS-9960
constexpr uint8_t I2C_SDA_PIN = 21;
constexpr uint8_t I2C_SCL_PIN = 22;

// =====================================================
// CORES RGB565 PARA O DISPLAY
// =====================================================

constexpr uint16_t C_BLACK    = 0x0000;
constexpr uint16_t C_WHITE    = 0xFFFF;
constexpr uint16_t C_DARKGREY = 0x4208;
constexpr uint16_t C_CYAN     = 0x07FF;
constexpr uint16_t C_RED      = 0xF800;
constexpr uint16_t C_YELLOW   = 0xFFE0;
constexpr uint16_t C_GREEN    = 0x07E0;
constexpr uint16_t C_BLUE     = 0x03FF;
constexpr uint16_t C_ORANGE   = 0xFD20;

// =====================================================
// CONFIGURACOES DO JOGO E REGRAS
// =====================================================

constexpr uint8_t CARD_COUNT = 4;
constexpr uint8_t PERMUTATION_COUNT = 24;
constexpr uint8_t SAMPLES_PER_READING = 8;

constexpr float MAX_COLOR_DISTANCE = 0.10f; // Ajustar apos testes reais

constexpr uint32_t DEBOUNCE_MS = 50;
constexpr uint32_t COMBO_WINDOW_MS = 180;
constexpr uint16_t SENSOR_SAMPLE_DELAY_MS = 80;

String currentRuleHint = "Aguardando serial...";

static unsigned long lastTimerDraw = 0;

const char *CARD_NAMES[CARD_COUNT] = {
  "Vermelho",
  "Amarelo",
  "Verde",
  "Azul"
};

const char *CARD_SHORT[CARD_COUNT] = {
  "VM",
  "AM",
  "VD",
  "AZ"
};

const uint16_t CARD_UI_COLORS[CARD_COUNT] = {
  C_RED,
  C_YELLOW,
  C_GREEN,
  C_BLUE
};

// =====================================================
// OBJETOS GLOBAIS
// =====================================================

SPIClass tftSPI(VSPI);
Adafruit_ST7789 tft = Adafruit_ST7789(&tftSPI, TFT_CS_PIN, TFT_DC_PIN, TFT_RST_PIN);
SparkFun_APDS9960 colorSensor;

struct ColorSample {
  float r;
  float g;
  float b;
  uint16_t clear;
};

struct ButtonTracker {
  uint8_t pin;
  bool stableState;
  bool lastReading;
  uint32_t lastDebounceTime;
  uint32_t lastPressTime;
};

ButtonTracker btnA = {BTN_A_PIN, HIGH, HIGH, 0, 0};
ButtonTracker btnB = {BTN_B_PIN, HIGH, HIGH, 0, 0};

// Referencias fixas medidas com o APDS-9960.
// Ordem obrigatoria: Vermelho, Amarelo, Verde, Azul.
ColorSample referenceCards[CARD_COUNT] = {
  {10.00f,  4.00f,  5.00f, 16}, // 1 - Vermelho
  {13.38f, 12.50f,  8.38f, 30}, // 2 - Amarelo
  { 9.62f, 13.00f,  8.75f, 26}, // 3 - Verde
  { 3.88f,  8.50f, 11.62f, 22}  // 4 - Azul
};

uint8_t targetSequence[CARD_COUNT];
uint8_t enteredSequence[CARD_COUNT];

uint8_t enteredCount = 0;
uint8_t attempts = 0;

bool sensorReady = false;

enum GameState {
  STATE_ENTERING,
  STATE_SUCCESS,
  STATE_ERROR
};

GameState state = STATE_ENTERING;

enum RuleChannel {
  CH_RED_NORM,
  CH_GREEN_NORM,
  CH_BLUE_NORM,
  CH_CLEAR_RAW
};

// Declarações antecipadas
void showEnterScreen();
void showResultScreen(bool unlocked);
void showStatusPopup(const char *title, const String &line1, const String &line2, uint16_t color);
void calcularSequenciaSePronta();
int ultimoDigitoNumerico(const char *valor);
const char* nomeCanalAtual();
void drawHeaderTimer();
void resetEnteredSequence();

void exibirTelaAtual() {
  if (state == STATE_ENTERING) showEnterScreen();
  else if (state == STATE_SUCCESS) showResultScreen(true);
  else if (state == STATE_ERROR) showResultScreen(false);
}

void drawDica() {
  tft.fillScreen(C_BLACK);
  tft.setTextWrap(false);

  tft.setTextSize(2);
  tft.setTextColor(C_YELLOW);
  tft.setCursor(8, 8);
  tft.print("DICA RECEBIDA");

  tft.drawFastHLine(8, 28, 224, C_DARKGREY);

  char origem[24];
  if (grupoOrigemDica > 0) {
    snprintf(origem, sizeof(origem), "De: Grupo %d", grupoOrigemDica);
  } else {
    snprintf(origem, sizeof(origem), "De: Central");
  }
  tft.setTextSize(1);
  tft.setTextColor(C_CYAN);
  tft.setCursor(8, 35);
  tft.print(origem);

  tft.setTextColor(C_GREEN);
  size_t len = strlen(conteudoDica);
  if (len <= 11) {
    tft.setTextSize(2);
    tft.setCursor(8, 56);
    tft.print(conteudoDica);
  } else {
    tft.setTextSize(2);
    tft.setTextWrap(true);
    tft.setCursor(8, 52);
    tft.print(conteudoDica);
    tft.setTextWrap(false);
  }

  tft.setTextSize(1);
  tft.setTextColor(C_DARKGREY);
  tft.setCursor(8, 118);
  tft.print("A/B: fechar dica");
}

void fecharDica() {
  temDicaNova = false;
  temDicaAtiva = false;
  exibirTelaAtual();
}

void ativarModoStandalone() {
  modoStandalone = true;
  jogoRodando = true;
  minhaVez = true;
  jaResolvido = false;
  temDicaNova = false;
  temDicaAtiva = false;
  attempts = 0;
  state = STATE_ENTERING;
  resetEnteredSequence();

  if (!serialRecebido || ultimoDigitoNumerico(serialBomba) < 0) {
    uint16_t sufixo = (uint16_t)((millis() % 8999UL) + 1000UL);
    snprintf(serialBomba, sizeof(serialBomba), "LOC-%u", sufixo);
    serialRecebido = true;
  }

  regraCalculada = false;
  calcularSequenciaSePronta();

  Serial.printf("[STANDALONE] Ativado pelos dois botoes! SN=%s\n", serialBomba);
  showStatusPopup("MODO STAND-ALONE", "Sem servidor ativo", String("SN local: ") + serialBomba, C_YELLOW);
  delay(1000);
  showEnterScreen();
}

void callbackMqtt(char* topic, byte* payload, unsigned int length) {
  if (modoStandalone) return;

  char msg[64];
  if (length >= sizeof(msg)) length = sizeof(msg) - 1;
  memcpy(msg, payload, length);
  msg[length] = '\0';

  while (length > 0 && (msg[length - 1] == '\r' || msg[length - 1] == '\n' || msg[length - 1] == ' ')) {
    msg[--length] = '\0';
  }

  Serial.printf("[MQTT] Mensagem em [%s]: %s\n", topic, msg);

  if (strcmp(topic, "jogo/estado") == 0) {
    if (strcmp(msg, "START") == 0 || strcmp(msg, "RESET") == 0) {
      jogoRodando = true;
      jaResolvido = false;
      temDicaNova = false;
      temDicaAtiva = false;
      attempts = 0;
      enteredCount = 0;
      memset(enteredSequence, 0, sizeof(enteredSequence));
      regraCalculada = false;
      minhaVez = false;
      state = STATE_ENTERING;
      Serial.println("[JOGO] Partida iniciada/resetada.");
      calcularSequenciaSePronta();
    } else if (strcmp(msg, "VICTORY") == 0 || strcmp(msg, "DEFEAT") == 0) {
      jogoRodando = false;
      temDicaNova = false;
      temDicaAtiva = false;
      Serial.println("[JOGO] Partida encerrada.");
    }
  }
  else if (strcmp(topic, "jogo/modulo/ativo") == 0) {
    int idAtivo = atoi(msg);
    minhaVez = (idAtivo == MODULO_NUM);
    Serial.printf("[TURNO] Módulo ativo: %d (Minha vez? %s)\n", idAtivo, minhaVez ? "SIM" : "NAO");
  }
  else if (strcmp(topic, "jogo/serial") == 0) {
    strncpy(serialBomba, msg, sizeof(serialBomba) - 1);
    serialBomba[sizeof(serialBomba) - 1] = '\0';
    serialRecebido = (ultimoDigitoNumerico(serialBomba) >= 0);
    regraCalculada = false;
    Serial.printf("[SERIAL] Bomba SN: %s (valido=%s)\n", serialBomba, serialRecebido ? "SIM" : "NAO");
    calcularSequenciaSePronta();
  }
  else if (strcmp(topic, "jogo/tempo") == 0) {
    tempoRestante = atoi(msg);
    if (!temDicaAtiva) {
      drawHeaderTimer();
    }
  }
  else {
    int idOrigem = 0;
    int pos = 0;
    if (sscanf(topic, "jogo/modulo/" MODULO_ID "/dica/%d%n", &idOrigem, &pos) == 1 && topic[pos] == '\0') {
      grupoOrigemDica = idOrigem;
      strncpy(conteudoDica, msg, sizeof(conteudoDica) - 1);
      conteudoDica[sizeof(conteudoDica) - 1] = '\0';
      temDicaNova = true;
      temDicaAtiva = true;
      Serial.printf("[DICA] Recebida de Grupo %d: %s\n", grupoOrigemDica, conteudoDica);
    }
  }
}

void reconectarMQTT() {
  if (modoStandalone) return;

  while (!client.connected() && !modoStandalone) {
    Serial.print("[MQTT] Conectando ao broker... ");
    if (client.connect("Modulo_" MODULO_ID,
                       "jogo/modulo/" MODULO_ID "/status",
                       0,
                       true,
                       "OFFLINE")) {

      Serial.println("Conectado!");
      client.publish("jogo/modulo/" MODULO_ID "/status", "ONLINE", true);

      client.subscribe("jogo/estado");
      client.subscribe("jogo/serial");
      client.subscribe("jogo/modulo/ativo");
      client.subscribe("jogo/tempo");
      client.subscribe("jogo/modulo/" MODULO_ID "/dica/+");
    } else {
      Serial.printf("Falha (rc=%d). Tentando em 1s...\n", client.state());
      delay(1000);
    }
  }
}

bool checkButtonClick(ButtonTracker &btn, const char *debugName) {
  bool reading = digitalRead(btn.pin);
  uint32_t now = millis();

  if (reading != btn.lastReading) {
    btn.lastDebounceTime = now;
    btn.lastReading = reading;
  }

  if ((now - btn.lastDebounceTime) > DEBOUNCE_MS) {
    if (reading != btn.stableState) {
      btn.stableState = reading;
      if (btn.stableState == LOW) {
        btn.lastPressTime = now;
        Serial.printf("[ENTRADA] %s pressionado (GPIO %u)\n", debugName, btn.pin);
        return true;
      }
    }
  }

  return false;
}

float getCardMetric(const ColorSample &card, RuleChannel channel) {
  float total = card.r + card.g + card.b;
  if (total <= 0.0f) total = 1.0f;

  switch (channel) {
    case CH_RED_NORM:   return card.r / total;
    case CH_GREEN_NORM: return card.g / total;
    case CH_BLUE_NORM:  return card.b / total;
    case CH_CLEAR_RAW:  return (float)card.clear;
  }
  return 0.0f;
}

void buildSequenceByChannel(RuleChannel channel, bool ascending, uint8_t output[CARD_COUNT]) {
  uint8_t ids[CARD_COUNT] = {1, 2, 3, 4};
  float metrics[CARD_COUNT];

  for (uint8_t i = 0; i < CARD_COUNT; i++) {
    metrics[i] = getCardMetric(referenceCards[i], channel);
  }

  for (uint8_t i = 1; i < CARD_COUNT; i++) {
    uint8_t keyId = ids[i];
    float keyVal  = metrics[i];
    int8_t j = i - 1;

    while (j >= 0 && (ascending ? (metrics[j] > keyVal) : (metrics[j] < keyVal))) {
      ids[j + 1]     = ids[j];
      metrics[j + 1] = metrics[j];
      j--;
    }
    ids[j + 1]     = keyId;
    metrics[j + 1] = keyVal;
  }

  for (uint8_t i = 0; i < CARD_COUNT; i++) {
    output[i] = ids[i];
  }
}

RuleChannel canalDoSerial(const char *serial) {
  uint8_t soma = 0;
  for (size_t i = 0; serial[i] != '\0'; i++) {
    if (serial[i] >= '0' && serial[i] <= '9') soma += (uint8_t)(serial[i] - '0');
  }
  return (RuleChannel)(soma % 4);
}

const char* nomeCanalAtual() {
  static const char *nomes[] = {"vermelho", "verde", "azul", "intensidade"};
  return nomes[(uint8_t)canalDoSerial(serialBomba)];
}

int ultimoDigitoNumerico(const char *valor) {
  int ultimo = -1;
  for (size_t i = 0; valor[i] != '\0'; i++) {
    if (valor[i] >= '0' && valor[i] <= '9') {
      ultimo = valor[i] - '0';
    }
  }
  return ultimo;
}

void calcularSequenciaSePronta() {
  if (regraCalculada) return;

  if (!serialRecebido) {
    currentRuleHint = "Aguardando serial...";
    return;
  }

  int ultimoDigito = ultimoDigitoNumerico(serialBomba);
  if (ultimoDigito < 0) return;

  RuleChannel canal = canalDoSerial(serialBomba);
  bool crescente = ((ultimoDigito % 2) == 0);

  buildSequenceByChannel(canal, crescente, targetSequence);
  regraCalculada = true;
  currentRuleHint = "Apresente os 4 cartoes";

  Serial.printf(
    "[REGRA] Serial=%s | Canal=%s | Ultimo digito=%d | Ordem=%s\n",
    serialBomba,
    nomeCanalAtual(),
    ultimoDigito,
    crescente ? "CRESCENTE" : "DECRESCENTE"
  );

  Serial.printf(
    "[REGRA] Sequencia: %u -> %u -> %u -> %u\n",
    targetSequence[0],
    targetSequence[1],
    targetSequence[2],
    targetSequence[3]
  );
}

// =====================================================
// INTERFACE GRAFICA NO DISPLAY (240x135)
// =====================================================

void drawHeader(const char *subtitle, uint16_t color = C_CYAN) {
  tft.fillScreen(C_BLACK);
  tft.setTextWrap(false);

  tft.setTextSize(2);
  tft.setTextColor(color);
  tft.setCursor(8, 16);
  tft.print("COFRE CROMATICO");

  tft.drawFastHLine(8, 36, 224, C_DARKGREY);

  if (subtitle && strlen(subtitle) > 0) {
    tft.setTextSize(1);
    tft.setTextColor(modoStandalone ? C_YELLOW : (minhaVez ? C_GREEN : C_ORANGE));
    tft.setCursor(8, 42);
    tft.print(subtitle);
  }
}

void drawHeaderTimer() {
  tft.fillRect(8, 4, 224, 10, C_BLACK);

  tft.setTextSize(1);
  tft.setTextColor(C_YELLOW);
  tft.setCursor(8, 4);
  if (modoStandalone) {
    tft.printf("SN: %s | STAND-ALONE", serialBomba);
  } else {
    tft.printf("SN: %s | T: %ds", serialBomba, tempoRestante);
  }
}

void drawCardSlots(const uint8_t slots[CARD_COUNT], uint8_t filledCount) {
  const int16_t startX = 8;
  const int16_t startY = 74;
  const int16_t boxW   = 50;
  const int16_t boxH   = 36;
  const int16_t gap    = 8;

  for (uint8_t i = 0; i < CARD_COUNT; i++) {
    int16_t x = startX + i * (boxW + gap);

    if (i < filledCount && slots[i] >= 1 && slots[i] <= 4) {
      uint8_t id = slots[i];
      uint16_t bg = CARD_UI_COLORS[id - 1];
      uint16_t fg = (id == 2 || id == 3) ? C_BLACK : C_WHITE;

      tft.fillRoundRect(x, startY, boxW, boxH, 5, bg);
      tft.drawRoundRect(x, startY, boxW, boxH, 5, C_WHITE);

      tft.setTextSize(2);
      tft.setTextColor(fg);
      tft.setCursor(x + 14, startY + 10);
      tft.print(CARD_SHORT[id - 1]);
    } else {
      tft.drawRoundRect(x, startY, boxW, boxH, 5, C_DARKGREY);
      tft.setTextSize(1);
      tft.setTextColor(C_DARKGREY);
      tft.setCursor(x + 22, startY + 14);
      tft.print(i + 1);
    }
  }
}

void showStatusPopup(const char *title, const String &line1, const String &line2, uint16_t color = C_CYAN) {
  drawHeader(title, color);
  tft.setTextSize(1);
  tft.setTextColor(C_WHITE);
  tft.setCursor(8, 62);
  tft.print(line1);
  tft.setCursor(8, 82);
  tft.print(line2);
}

void showEnterScreen() {
  if (!minhaVez && !modoStandalone) {
    showStatusPopup("MODULO TRAVADO", "Nao e o seu turno atual.", "A+B: modo stand-alone", C_ORANGE);
    return;
  }

  if (!regraCalculada) {
    showStatusPopup("AGUARDANDO SERIAL", "Aguardando SN da bomba", "A+B: modo stand-alone", C_ORANGE);
    return;
  }

  drawHeader(modoStandalone ? "STAND-ALONE: CARTOES" : "APRESENTE OS CARTOES", C_CYAN);
  drawCardSlots(enteredSequence, enteredCount);

  tft.setTextSize(1);
  if (enteredCount < CARD_COUNT) {
    tft.setTextColor(C_GREEN);
    tft.setCursor(8, 118);
    tft.printf("A: ler %uo cartao", enteredCount + 1);
    if (enteredCount > 0) {
      tft.setTextColor(C_ORANGE);
      tft.setCursor(150, 118);
      tft.print("B: limpar");
    }
  } else {
    tft.setTextColor(C_GREEN);
    tft.setCursor(8, 118);
    tft.print("Aperte B p/ validar!");
  }
}

void showResultScreen(bool unlocked) {
  if (unlocked) {
    drawHeader("COFRE DESBLOQUEADO!", C_GREEN);
    tft.setTextSize(1);
    tft.setTextColor(C_WHITE);
    tft.setCursor(8, 56);
    tft.print("Desafio concluido com sucesso!");
  } else {
    drawHeader("SENHA INCORRETA!", C_RED);
    tft.setTextSize(1);
    tft.setTextColor(C_WHITE);
    tft.setCursor(8, 56);
    tft.printf("Strike! Tentativa #%u", attempts);
  }

  drawCardSlots(enteredSequence, CARD_COUNT);

  tft.setTextSize(1);
  tft.setTextColor(C_YELLOW);
  tft.setCursor(8, 118);
  if (unlocked && modoStandalone) {
    tft.print("A: jogar novamente");
  } else {
    tft.print(unlocked ? "Aguardando proximo..." : "A: tentar de novo");
  }
}

bool readColor(ColorSample &result) {
  if (!sensorReady) return false;

  uint32_t sumR = 0, sumG = 0, sumB = 0, sumC = 0;

  for (uint8_t i = 0; i < SAMPLES_PER_READING; i++) {
    uint16_t r = 0, g = 0, b = 0, c = 0;
    if (!colorSensor.readRedLight(r) || !colorSensor.readGreenLight(g) ||
        !colorSensor.readBlueLight(b) || !colorSensor.readAmbientLight(c)) {
      Serial.printf("[SENSOR] Falha ao ler canais na amostra %u/%u\n",
                    i + 1, SAMPLES_PER_READING);
      return false;
    }
    sumR += r; sumG += g; sumB += b; sumC += c;
    delay(SENSOR_SAMPLE_DELAY_MS);
  }

  result.r = (float)sumR / SAMPLES_PER_READING;
  result.g = (float)sumG / SAMPLES_PER_READING;
  result.b = (float)sumB / SAMPLES_PER_READING;
  result.clear = (uint16_t)(sumC / SAMPLES_PER_READING);

  return (result.r + result.g + result.b) > 0.0f;
}

float colorDistance(const ColorSample &a, const ColorSample &b) {
  float totalA = a.r + a.g + a.b;
  float totalB = b.r + b.g + b.b;
  if (totalA <= 0.0f || totalB <= 0.0f) return 999.0f;

  float dr = (a.r / totalA) - (b.r / totalB);
  float dg = (a.g / totalA) - (b.g / totalB);
  float db = (a.b / totalA) - (b.b / totalB);
  return sqrtf(dr * dr + dg * dg + db * db);
}

uint8_t identifyCard(const ColorSample &sample) {
  float bestDistance = 999.0f;
  uint8_t bestId = 0;

  for (uint8_t i = 0; i < CARD_COUNT; i++) {
    float distance = colorDistance(sample, referenceCards[i]);
    if (distance < bestDistance) {
      bestDistance = distance;
      bestId = i + 1;
    }
  }

  Serial.printf("[CARTAO] Melhor candidato=%u | distancia=%.4f | limite=%.4f\n",
                bestId, bestDistance, MAX_COLOR_DISTANCE);
  return (bestDistance <= MAX_COLOR_DISTANCE) ? bestId : 0;
}

void resetEnteredSequence() {
  enteredCount = 0;
  memset(enteredSequence, 0, sizeof(enteredSequence));
}

bool sequenceContains(uint8_t id) {
  for (uint8_t i = 0; i < enteredCount; i++) {
    if (enteredSequence[i] == id) return true;
  }
  return false;
}

void captureSequenceCard() {
  if (!minhaVez && !modoStandalone) return;
  if (!regraCalculada) {
    calcularSequenciaSePronta();
    if (!regraCalculada) {
      showEnterScreen();
      return;
    }
  }

  if (enteredCount >= CARD_COUNT) {
    showStatusPopup("4 CARTOES LIDOS!", "Aperte B p/ validar!", "", C_YELLOW);
    delay(1000);
    showEnterScreen();
    return;
  }

  showStatusPopup("IDENTIFICANDO...", String("Posicao ") + String(enteredCount + 1) + " de 4", "Mantenha parado", C_CYAN);

  ColorSample sample;
  if (!readColor(sample)) {
    showStatusPopup("LEITURA INVALIDA", "Aproxime melhor", "Tente novamente", C_RED);
    delay(1000);
    showEnterScreen();
    return;
  }

  uint8_t id = identifyCard(sample);
  if (id == 0) {
    showStatusPopup("NAO RECONHECIDO", "Cor fora do padrao", "Tente novamente", C_ORANGE);
    delay(1000);
    showEnterScreen();
    return;
  }

  if (sequenceContains(id)) {
    showStatusPopup("CARTAO REPETIDO", "Cada cor 1 unica vez", "Use outra cor", C_ORANGE);
    