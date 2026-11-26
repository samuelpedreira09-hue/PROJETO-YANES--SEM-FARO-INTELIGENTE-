#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <atomic>

// Ajuste o mesmo prefixo em web/app.js se outra equipe usar este projeto.
constexpr char WIFI_SSID[] = "Wokwi-GUEST";
constexpr char MQTT_HOST[] = "broker.hivemq.com";
constexpr uint16_t MQTT_PORT = 1883;
constexpr char TOPIC_STATUS[] = "senai/feira/samuel/onda-verde-01/status";
constexpr char TOPIC_COMMAND[] = "senai/feira/samuel/onda-verde-01/comando";

constexpr uint8_t PIN_A_VERDE = 13, PIN_A_AMARELO = 12, PIN_A_VERMELHO = 14;
constexpr uint8_t PIN_B_VERDE = 27, PIN_B_AMARELO = 26, PIN_B_VERMELHO = 25;
constexpr uint8_t PIN_TRIG_1 = 5, PIN_ECHO_1 = 18;
constexpr uint8_t PIN_TRIG_2 = 19, PIN_ECHO_2 = 21;

constexpr uint32_t FASE_VERDE_MS = 5000;
constexpr uint32_t FASE_AMARELA_MS = 2000;
constexpr uint32_t JANELA_MS = 10000;
constexpr uint32_t DESLOCAMENTO_MS = 2000;
constexpr uint32_t ONDA_MS = 8000;
constexpr uint32_t BLOQUEIO_MS = 2000;
constexpr uint32_t LIBERACAO_MS = 1000;
constexpr uint32_t TELEMETRIA_MS = 1000;
constexpr uint32_t INTERVALO_SENSOR_MS = 35;
constexpr uint32_t ECHO_TIMEOUT_US = 9000;
constexpr uint8_t MAX_PASSAGENS = 128;
constexpr float OCUPADO_CM = 12.0f;
constexpr float LIVRE_CM = 15.0f;

enum Cor : uint8_t { VERMELHO = 0, AMARELO = 1, VERDE = 2 };
enum Modo : uint8_t { NORMAL, ONDA_VERDE, BLOQUEADO };
enum Comando : uint8_t { FORCAR_ONDA, VOLTAR_AUTO };

struct Telemetria {
  uint8_t luzA;
  uint8_t luzB;
  uint8_t carros;
  Modo modo;
};

QueueHandle_t filaComandos;
QueueHandle_t filaTelemetria;
Modo modo = NORMAL;
Cor luzA = VERMELHO, luzB = VERMELHO;
uint8_t fase = 0;
uint32_t inicioFase = 0, inicioOnda = 0;
uint32_t ultimaTelemetria = 0, ultimoSensor = 0;
uint32_t passagens[MAX_PASSAGENS] = {};
uint8_t quantidade = 0;
bool sensor1Armado = false; // Rearma somente após observar distância livre válida.
bool lerSensor1Agora = true;
bool saidaOcupada = false, saidaLivre = false;
uint32_t inicioOcupacao = 0, inicioLiberacao = 0;
bool ocupadoConfirmando = false, livreConfirmando = false;
bool telemetriaAlterada = true;
std::atomic<bool> bloqueioParaRede(false);

const char *nomeModo(Modo valor) {
  switch (valor) {
    case NORMAL: return "NORMAL";
    case ONDA_VERDE: return "ONDA_VERDE";
    default: return "BLOQUEADO";
  }
}

// Esta é a única função que escreve nos seis LEDs. As cores publicadas vêm
// destas mesmas variáveis, atualizadas depois da escrita física.
void aplicarLuzes(Cor a, Cor b) {
  if (a == luzA && b == luzB) return;
  const uint8_t pinosA[] = {PIN_A_VERMELHO, PIN_A_AMARELO, PIN_A_VERDE};
  const uint8_t pinosB[] = {PIN_B_VERMELHO, PIN_B_AMARELO, PIN_B_VERDE};
  for (uint8_t pin : pinosA) digitalWrite(pin, LOW);
  for (uint8_t pin : pinosB) digitalWrite(pin, LOW);
  digitalWrite(pinosA[a], HIGH);
  digitalWrite(pinosB[b], HIGH);
  luzA = a;
  luzB = b;
  telemetriaAlterada = true;
}

void mudarModo(Modo novo) {
  if (modo == novo) return;
  modo = novo;
  bloqueioParaRede.store(novo == BLOQUEADO);
  telemetriaAlterada = true;
  Serial.printf("Modo: %s\n", nomeModo(modo));
}

void limparJanela() {
  if (quantidade == 0) return;
  quantidade = 0;
  telemetriaAlterada = true;
}

void expirarPassagens(uint32_t agora) {
  uint8_t remover = 0;
  while (remover < quantidade && agora - passagens[remover] > JANELA_MS) remover++;
  if (remover == 0) return;
  for (uint8_t i = remover; i < quantidade; i++) passagens[i - remover] = passagens[i];
  quantidade -= remover;
  telemetriaAlterada = true;
}

void iniciarNormal(uint32_t agora) {
  limparJanela();
  fase = 0;
  inicioFase = agora;
  mudarModo(NORMAL);
  aplicarLuzes(VERDE, VERMELHO);
}

void iniciarOnda(uint32_t agora) {
  inicioOnda = agora;
  mudarModo(ONDA_VERDE);
  aplicarLuzes(VERDE, VERMELHO);
}

void registrarEntrada(uint32_t agora) {
  if (modo != NORMAL) return;
  expirarPassagens(agora);
  if (quantidade == MAX_PASSAGENS) {
    for (uint8_t i = 1; i < MAX_PASSAGENS; i++) passagens[i - 1] = passagens[i];
    quantidade--;
  }
  passagens[quantidade++] = agora;
  telemetriaAlterada = true;
  Serial.printf("Passagem na entrada; carros em 10 s: %u\n", quantidade);
  if (quantidade >= 3) iniciarOnda(agora);
}

// Só a transição livre -> ocupado conta. Leituras inválidas ou entre 12 e
// 15 cm não alteram a trava; um carro parado permanece contado uma única vez.
void atualizarEntrada(float cm, uint32_t agora) {
  if (cm < OCUPADO_CM && sensor1Armado) {
    sensor1Armado = false;
    registrarEntrada(agora);
  } else if (cm >= LIVRE_CM) {
    sensor1Armado = true;
  }
}

// Bloqueio tem prioridade sobre as fases, a onda e os comandos. Uma leitura
// inválida interrompe a confirmação contínua, mas não libera o bloqueio.
void atualizarSaida(bool valida, float cm, uint32_t agora) {
  if (!valida) {
    ocupadoConfirmando = false;
    livreConfirmando = false;
    return;
  }
  saidaOcupada = cm < OCUPADO_CM;
  saidaLivre = cm >= LIVRE_CM;
  if (modo != BLOQUEADO) {
    if (saidaOcupada) {
      if (!ocupadoConfirmando) {
        inicioOcupacao = agora;
        ocupadoConfirmando = true;
      } else if (agora - inicioOcupacao >= BLOQUEIO_MS) {
        ocupadoConfirmando = false;
        livreConfirmando = false;
        mudarModo(BLOQUEADO);
        aplicarLuzes(VERMELHO, VERDE);
      }
    } else {
      ocupadoConfirmando = false;
    }
  } else {
    if (saidaLivre) {
      if (!livreConfirmando) {
        inicioLiberacao = agora;
        livreConfirmando = true;
      } else if (agora - inicioLiberacao >= LIBERACAO_MS) {
        livreConfirmando = false;
        // Descarta pedidos que chegaram enquanto a saída estava bloqueada.
        Comando descartado;
        while (xQueueReceive(filaComandos, &descartado, 0) == pdTRUE) {
          Serial.println("Comando ignorado: recebido durante bloqueio");
        }
        iniciarNormal(agora);
      }
    } else {
      livreConfirmando = false;
    }
  }
}

// Um disparo por vez evita que os ecos dos dois HC-SR04 se confundam.
void lerUmSensor(uint32_t agora) {
  if (agora - ultimoSensor < INTERVALO_SENSOR_MS) return;
  ultimoSensor = agora;
  const bool primeiro = lerSensor1Agora;
  lerSensor1Agora = !lerSensor1Agora;
  const uint8_t trig = primeiro ? PIN_TRIG_1 : PIN_TRIG_2;
  const uint8_t echo = primeiro ? PIN_ECHO_1 : PIN_ECHO_2;
  digitalWrite(trig, LOW);
  delayMicroseconds(2);
  digitalWrite(trig, HIGH);
  delayMicroseconds(10);
  digitalWrite(trig, LOW);
  const unsigned long pulso = pulseIn(echo, HIGH, ECHO_TIMEOUT_US);
  const bool valida = pulso > 0;
  const float cm = pulso / 58.0f;
  const uint32_t medidoEm = millis();
  if (primeiro) {
    if (valida) atualizarEntrada(cm, medidoEm);
  } else {
    atualizarSaida(valida, cm, medidoEm);
  }
}

void avancarFase(uint32_t agora) {
  if (modo == ONDA_VERDE) {
    const uint32_t decorrido = agora - inicioOnda;
    if (decorrido >= ONDA_MS) iniciarNormal(agora);
    else if (decorrido >= DESLOCAMENTO_MS) aplicarLuzes(VERDE, VERDE);
    return;
  }
  if (modo != NORMAL) return;
  const uint32_t duracao = (fase == 0 || fase == 2) ? FASE_VERDE_MS : FASE_AMARELA_MS;
  if (agora - inicioFase < duracao) return;
  fase = (fase + 1) % 4;
  inicioFase = agora;
  switch (fase) {
    case 0: aplicarLuzes(VERDE, VERMELHO); break;
    case 1: aplicarLuzes(AMARELO, VERMELHO); break;
    case 2: aplicarLuzes(VERMELHO, VERDE); break;
    default: aplicarLuzes(VERMELHO, AMARELO); break;
  }
}

void processarComandos(uint32_t agora) {
  Comando comando;
  while (xQueueReceive(filaComandos, &comando, 0) == pdTRUE) {
    if (modo == BLOQUEADO) {
      Serial.println("Comando ignorado: saida bloqueada");
    } else if (comando == FORCAR_ONDA && modo == NORMAL) {
      Serial.println("Comando aceito: FORCAR_ONDA_VERDE");
      iniciarOnda(agora);
    } else if (comando == VOLTAR_AUTO && modo == ONDA_VERDE) {
      Serial.println("Comando aceito: AUTO");
      iniciarNormal(agora);
    } else {
      Serial.println("Comando ignorado: modo atual");
    }
  }
}

void enviarEstadoParaRede(uint32_t agora) {
  if (!telemetriaAlterada && agora - ultimaTelemetria < TELEMETRIA_MS) return;
  Telemetria estado = {static_cast<uint8_t>(luzA), static_cast<uint8_t>(luzB), quantidade, modo};
  xQueueOverwrite(filaTelemetria, &estado);
  telemetriaAlterada = false;
  ultimaTelemetria = agora;
}

void receberMqtt(char *topico, byte *dados, unsigned int tamanho) {
  if (strcmp(topico, TOPIC_COMMAND) != 0 || tamanho == 0 || tamanho >= 32) return;
  char texto[32];
  memcpy(texto, dados, tamanho);
  texto[tamanho] = '\0';
  Comando comando;
  if (strcmp(texto, "FORCAR_ONDA_VERDE") == 0) comando = FORCAR_ONDA;
  else if (strcmp(texto, "AUTO") == 0) comando = VOLTAR_AUTO;
  else {
    Serial.println("Comando ignorado: desconhecido");
    return;
  }
  if (bloqueioParaRede.load()) {
    Serial.println("Comando ignorado: saida bloqueada");
    return;
  }
  if (xQueueSend(filaComandos, &comando, 0) != pdTRUE) {
    Serial.println("Comando ignorado: fila cheia");
  }
}

// Só esta tarefa usa Wi-Fi e o cliente MQTT. Conexões, DNS e reconexões podem
// esperar pela rede sem segurar o loop que lê sensores e controla os LEDs.
void tarefaRede(void *) {
  WiFiClient transporte;
  transporte.setTimeout(1000);
  PubSubClient mqtt(transporte);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(receberMqtt);
  mqtt.setSocketTimeout(1);
  char clientId[40];
  snprintf(clientId, sizeof(clientId), "onda-verde-esp32-%llX", ESP.getEfuseMac());
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, "", 6);
  uint32_t ultimaTentativaWifi = millis();
  uint32_t ultimaTentativaMqtt = 0;
  Telemetria atual = {VERDE, VERMELHO, 0, NORMAL};
  bool publicar = false;
  for (;;) {
    Telemetria recebida;
    if (xQueueReceive(filaTelemetria, &recebida, 0) == pdTRUE) {
      atual = recebida;
      publicar = true;
    }
    if (WiFi.status() != WL_CONNECTED) {
      if (millis() - ultimaTentativaWifi >= 5000) {
        WiFi.disconnect();
        WiFi.begin(WIFI_SSID, "", 6);
        ultimaTentativaWifi = millis();
        Serial.println("Tentando reconectar Wi-Fi");
      }
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }
    if (!mqtt.connected() && millis() - ultimaTentativaMqtt >= 3000) {
      ultimaTentativaMqtt = millis();
      if (mqtt.connect(clientId)) {
        if (mqtt.subscribe(TOPIC_COMMAND)) {
          publicar = true; // Reenvia o estado atual após a reconexão.
          Serial.println("MQTT conectado");
        } else {
          mqtt.disconnect();
          Serial.println("Falha na assinatura MQTT; nova tentativa em 3 s");
        }
      } else {
        Serial.println("MQTT indisponivel; controle local continua");
      }
    }
    if (mqtt.connected()) {
      mqtt.loop();
      if (publicar) {
        char mensagem[96];
        snprintf(mensagem, sizeof(mensagem),
                 "{\"luzA\":%u,\"luzB\":%u,\"carros\":%u,\"status\":\"%s\"}",
                 atual.luzA, atual.luzB, atual.carros, nomeModo(atual.modo));
        if (mqtt.publish(TOPIC_STATUS, mensagem, false)) publicar = false;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void setup() {
  Serial.begin(115200);
  const uint8_t leds[] = {PIN_A_VERDE, PIN_A_AMARELO, PIN_A_VERMELHO,
                          PIN_B_VERDE, PIN_B_AMARELO, PIN_B_VERMELHO};
  for (uint8_t pin : leds) pinMode(pin, OUTPUT);
  pinMode(PIN_TRIG_1, OUTPUT);
  pinMode(PIN_TRIG_2, OUTPUT);
  pinMode(PIN_ECHO_1, INPUT);
  pinMode(PIN_ECHO_2, INPUT);
  digitalWrite(PIN_TRIG_1, LOW);
  digitalWrite(PIN_TRIG_2, LOW);
  inicioFase = millis();
  aplicarLuzes(VERDE, VERMELHO);
  filaComandos = xQueueCreate(8, sizeof(Comando));
  filaTelemetria = xQueueCreate(1, sizeof(Telemetria));
  if (filaComandos && filaTelemetria) {
    enviarEstadoParaRede(millis());
    xTaskCreatePinnedToCore(tarefaRede, "rede", 6144, nullptr, 1, nullptr, 0);
  } else {
    Serial.println("Falha nas filas de rede; controle local ativo");
  }
  Serial.println("Controle local iniciado");
}

void loop() {
  const uint32_t agora = millis();
  lerUmSensor(agora);
  const uint32_t depoisDaLeitura = millis();
  expirarPassagens(depoisDaLeitura);
  // A leitura da saída e seu bloqueio acontecem antes dos comandos e fases.
  if (filaComandos) processarComandos(depoisDaLeitura);
  avancarFase(depoisDaLeitura);
  if (filaTelemetria) enviarEstadoParaRede(depoisDaLeitura);
  delay(1);
}
