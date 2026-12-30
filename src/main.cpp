// =============================================================================
//  CULTIVO — automação de estufa (ESP32-S3)
// =============================================================================
//  Luz (fotoperíodo + override manual), circulação de ar, enchimento automático da caixa d'água,
//  trava de acesso e sensores
//  de temperatura/umidade do ar e do solo. Interface local: OLED SSD1306 +
//  botão. Interface remota: dashboard na Hostinger (pasta hostinger/), que o
//  ESP32 consulta por HTTPS (conexão reaproveitada), com o estado atual a cada
//  5 s para o painel ficar ao vivo. A rede roda numa tarefa no núcleo 0; o loop() fica no núcleo 1.
//  Não há servidor HTTP no dispositivo.
//  Gravação do firmware só por USB.
//
//  WOKWI_SIMULATION: 1 = simulador (DHT22; SSID "Wokwi-GUEST" no secrets.h)
//                    0 = hardware (SHT40 via I2C)
//
//  PINOS
//    I2C (OLED + RTC DS1307 + SHT40): SDA 8, SCL 9
//    Solo capacitivo v1.2 (ADC) 6 | Caixa d'água RCWL-1655: TRIG 12, ECHO 13 (VCC 3,3 V, sem divisor)
//    DHT externo 16 | DHT interno 15 (só simulação)
//    Buzzer 17 | NeoPixel 4 (Wokwi) / 48 (placa) | Botão OLED 5 | Botão trava 19
//    Relés {42,41,40,39,38,37,36,35}:
//      0 Luz  1 Irrigacao (pino 41)  2 Ventilador  3 Umidificador (pino 39)
//      4 Circulacao de Ar (pino 38: exaustores de entrada e de saída juntos)  5 Aquecedor (pino 37)
//      6 Trava  7 Entrada de Agua (pino 35: enche a caixa d'água)
//
//  NVRAM do RTC: bytes 0-7 relés/modo/override da luz, 8-12 horários de luz.
//  Cópia de tudo isso na flash (NVS "estado"), que não depende da bateria do RTC.
//  NVS "clima": clima por VPD (fase, faixa de VPD e travas do aquecedor/umidificador)
//               e aquecedor noturno (chave "aq_not").
//  NVS "caixa": enchimento automático da caixa d'água (ativa, mínimo e máximo em %).
//  NVS "ota": versão pedida na última atualização remota, para conferir depois do reinício.
//
//  CALIBRAR NO HARDWARE: SOLO_MV_SECO/SOLO_MV_UMIDO, AGUA_SENSOR_ATE_FUNDO_CM (leitura com a caixa vazia), RELE_ATIVO_EM_BAIXO.
// =============================================================================

// Necessário em .cpp (o .ino incluía automaticamente).
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <RTClib.h>
#define WOKWI_SIMULATION 0

// Versão enviada ao painel (tela Dispositivo). Atualize a cada nova gravação.
#define FIRMWARE_VERSAO "2.17.0"
// Marca procurada pelo servidor no .bin enviado pelo painel (firmware.php): confirma que o arquivo é
// deste projeto e qual versão ele traz. Não mude o texto antes do "=".
const char FIRMWARE_MARCA[] = "SDEMETRA_FIRMWARE_VERSAO=" FIRMWARE_VERSAO ";";
#if !WOKWI_SIMULATION
#include <Adafruit_SHT4x.h>
#endif
#include <DHT.h>
#include <Adafruit_NeoPixel.h>
#include <WiFi.h>
#include <esp_now.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <esp_task_wdt.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <WiFiManager.h>
#include <time.h>
#include <math.h>

// Copie secrets.example.h para secrets.h (não versionado) e preencha.
#include "secrets.h"

// ---------------- WIFI E CONEXÃO COM O PAINEL ----------------
// O portal "SmartDemetra-Setup" (192.168.4.1) grava rede, endereço do painel e token
// na memória (NVS). Sem nada gravado, valem os valores do secrets.h.
const char* PORTAL_SSID = "SmartDemetra-Setup";
const unsigned long PORTAL_TIMEOUT_S = 300;         // fecha o portal após 5 min
const unsigned long BOTAO_PORTAL_MS = 3000;         // segurar o botão do OLED ao ligar
const unsigned long RETENTATIVA_VINCULO_MS = 30000;
const char* TOKEN_HW_PREFIXO = "sd_hw_";
Preferences prefs;
String cfgSsid, cfgSenha, cfgUrl, cfgToken, cfgVinculo;
unsigned long ultimaTentativaVinculoEm = 0;

// Envio de leitura pra Hostinger (independente do histórico local).
const unsigned long INTERVALO_ENVIO_LEITURA_HOSTINGER_MS = 20UL * 1000UL; // 20 segundos (gravado no banco)
unsigned long ultimoEnvioLeituraHostingerEm = 0;

const long GMT_OFFSET_SEC = -3 * 3600;
const int DAYLIGHT_OFFSET_SEC = 0;
const unsigned long WIFI_TIMEOUT_MS = 15000;
// 15 s: uma conexão com sinal fraco leva mais que os 5 s de antes e era abortada pela tentativa seguinte.
const unsigned long RETENTATIVA_WIFI_INICIAL_MS = 15000;
const int TENTATIVAS_WIFI_ANTES_DE_REINICIAR_RADIO = 3;  // só então desliga e religa o rádio
const unsigned long RETENTATIVA_WIFI_POSTERIOR_MS = 30000;
const unsigned long JANELA_WIFI_INICIAL_MS = 60000;
const unsigned long NTP_TIMEOUT_MS = 10000;
const unsigned long RETENTATIVA_NTP_MS = 60000;

// ---------------- PRAZOS COM millis() ----------------
// millis() volta a zero a cada 49,7 dias. Comparar "millis() >= prazo" falha perto da virada
// (ex.: a luz manual desligaria na hora). A diferença com sinal continua certa na virada.
inline bool prazoVencido(unsigned long prazo) { return (long)(millis() - prazo) >= 0; }
inline unsigned long msAtePrazo(unsigned long prazo) {
  long restante = (long)(prazo - millis());
  return restante > 0 ? (unsigned long)restante : 0;
}

// ---------------- HOSTINGER ----------------
// Toda a rede (HTTPS) roda numa tarefa própria no núcleo 0 (tarefaRede).
// O loop() fica no núcleo 1 com sensores, relés, OLED e clima, e nunca espera o servidor.
// As duas partes conversam só pelo que está protegido por mtxRede e pela fila de comandos.
const unsigned long HOSTINGER_HTTP_TIMEOUT_MS = 7000;
const unsigned long INTERVALO_ENVIO_COMANDOS_HOSTINGER_MS = 250; // eventos saem quase na hora
// Depois de uma falha (rede, erro 500, token recusado) espera antes de tentar o mesmo evento de novo.
// Antes repetia a cada 250 ms sem parar.
const unsigned long ESPERA_APOS_FALHA_COMANDO_MS = 5000;
unsigned long esperaEnvioComandoMs = INTERVALO_ENVIO_COMANDOS_HOSTINGER_MS;  // só na tarefa de rede
const int HOSTINGER_FILA_COMANDOS_MAX = 30;
String filaComandosHostinger[HOSTINGER_FILA_COMANDOS_MAX];   // protegida por mtxRede
int filaComandosInicio = 0;
int filaComandosFim = 0;
int filaComandosTotal = 0;
unsigned long ultimoEnvioComandoHostingerEm = 0;              // só na tarefa de rede

// Estado ao vivo pela própria Hostinger: leituras e relés a cada 5 s em estado_atual.php.
// O servidor guarda só o último (não cresce o banco); o histórico continua com 1 leitura a cada 20 s.
const unsigned long INTERVALO_ESTADO_HOSTINGER_MS = 5000;
unsigned long ultimoEstadoHostingerEm = 0;                    // loop()

// Polling da fila de comandos do dashboard.
const unsigned long INTERVALO_POLL_COMANDOS_HOSTINGER_MS = 4UL * 1000UL; // 4 segundos
unsigned long ultimaConsultaComandosPendentesEm = 0;          // só na tarefa de rede

// ---------------- TAREFA DE REDE (núcleo 0) ----------------
const uint32_t TAREFA_REDE_PILHA = 16384;  // TLS precisa de pilha folgada
const UBaseType_t TAREFA_REDE_PRIORIDADE = 1;
const BaseType_t TAREFA_REDE_NUCLEO = 0;   // o loop() do Arduino roda no núcleo 1
SemaphoreHandle_t mtxRede = nullptr;       // protege filas e "caixas de correio" abaixo
QueueHandle_t filaComandosRemotos = nullptr; // rede -> loop(): comandos do painel a aplicar

struct ComandoRemoto {
  char tipo[24];
  char alvo[32];
  char valor[64];
};
const int FILA_COMANDOS_REMOTOS_MAX = 16;

// Caixas de correio loop() -> rede (sempre a versão mais recente; protegidas por mtxRede).
String leituraParaEnviar;
bool temLeituraParaEnviar = false;
String estadoParaHostinger;         // estado_atual.php
bool temEstadoParaHostinger = false;
// Rede -> loop(): mensagem curta para o OLED (ex.: "Vinculado!").
char mensagemRedeOLED[24] = "";
bool temMensagemRedeOLED = false;

// ---------------- VIGIA DA CONEXÃO ----------------
// O Wi-Fi pode continuar "conectado" sem os dados chegarem ao servidor (roteador sem internet,
// DNS, memória para TLS esgotada, conexão travada). Antes nada tentava recuperar: o aparelho
// seguia funcionando localmente sem enviar nada. O vigia (no loop) age em etapas:
//   3 min sem resposta do servidor  -> derruba e reconecta o Wi-Fi (repete a cada 3 min)
//   10 min sem resposta             -> reinicia o ESP32 (relés manuais, fase e luz voltam da memória)
//   tarefa de rede parada há 2 min  -> reinicia o ESP32
// Depois de 3 reinícios seguidos sem resposta (servidor fora do ar), só reinicia a cada 1 h.
// Qualquer resposta HTTP conta (até um erro 401/500 prova que a rede chega ao servidor).
const unsigned long VIGIA_INTERVALO_MS = 10000;
const unsigned long VIGIA_RECONECTAR_WIFI_MS = 3UL * 60UL * 1000UL;
const unsigned long VIGIA_REINICIAR_MS = 10UL * 60UL * 1000UL;
const unsigned long VIGIA_REINICIAR_ESPACADO_MS = 60UL * 60UL * 1000UL;
const unsigned long VIGIA_TAREFA_TRAVADA_MS = 2UL * 60UL * 1000UL;
const uint32_t VIGIA_REINICIOS_ANTES_DE_ESPACAR = 3;
const unsigned long STATUS_REDE_SERIAL_MS = 60000;
// Watchdog do loop(): se ele parar por mais que isto (ex.: barramento I2C travado), o ESP32 reinicia.
const uint32_t WATCHDOG_LOOP_S = 15;
volatile unsigned long ultimaRespostaServidorEm = 0;  // rede: qualquer resposta HTTP
volatile unsigned long ultimaVoltaTarefaRedeEm = 0;   // rede: prova de vida da tarefa
volatile uint32_t falhasSeguidasServidor = 0;         // rede
bool tarefaRedeIniciada = false;
unsigned long vigiaReferenciaEm = 0;                  // loop(): início da contagem (Wi-Fi conectado)
unsigned long ultimaVerificacaoVigiaEm = 0;
unsigned long ultimaReconexaoForcadaEm = 0;
unsigned long ultimoStatusRedeSerialEm = 0;
// Sobrevivem ao ESP.restart() (não à falta de energia): por que o vigia reiniciou.
const uint32_t VIGIA_MARCADOR = 0x56494741;
RTC_NOINIT_ATTR uint32_t vigiaMarcador;
RTC_NOINIT_ATTR uint32_t vigiaReiniciosSeguidos;
RTC_NOINIT_ATTR uint32_t vigiaMotivo;          // 0 = nenhum, 1 = sem resposta do servidor, 2 = tarefa de rede travada
RTC_NOINIT_ATTR uint32_t vigiaSemRespostaSeg;

// Trava o mutex no construtor e solta no destrutor (não esquece de soltar em return).
struct TravaRede {
  TravaRede() { xSemaphoreTake(mtxRede, portMAX_DELAY); }
  ~TravaRede() { xSemaphoreGive(mtxRede); }
};


// ---------------- PINOS ----------------
#define SDA_PIN 8
#define SCL_PIN 9

#if WOKWI_SIMULATION
#define DHTPIN 15
#define DHTTYPE DHT22
#endif

// Sensor externo: DHT11 no hardware, DHT22 no Wokwi.
#define DHT_EXT_PIN 16
#if WOKWI_SIMULATION
#define DHT_EXT_TYPE DHT22
#else
#define DHT_EXT_TYPE DHT11
#endif

#define SOIL_PIN 6

// ---------------- SENSOR DE SOLO: Capacitive Soil Moisture Sensor v1.2 ----------------
// Saída analógica que CAI com a umidade: ~2,7 V no ar (seco) e ~1,1 V na água, alimentado em 3,3 V.
// Lido em milivolts (analogReadMilliVolts usa a calibração de fábrica do ADC do ESP32-S3).
// CALIBRAR: veja "Solo - mV" no monitor serial com o sensor no ar (SOLO_MV_SECO) e com ele
// mergulhado em água até a linha branca da placa, sem molhar os componentes (SOLO_MV_UMIDO).
const int SOLO_MV_SECO = 2700;           // mV com o sensor no ar
const int SOLO_MV_UMIDO = 1100;          // mV com o sensor na água
const int SOLO_MV_MINIMO_VALIDO = 300;   // abaixo: sensor solto ou sem alimentação
const int SOLO_MV_MAXIMO_VALIDO = 3150;  // acima: fio de sinal solto (entrada flutuando)
const int SOLO_AMOSTRAS = 16;            // leituras por ciclo; descarta as 4 maiores e as 4 menores
const int SOLO_FALHAS_PARA_INVALIDAR = 3; // ciclos seguidos fora da faixa até marcar "sem leitura"

// ---------------- CAIXA D'ÁGUA: sensor ultrassônico à prova d'água RCWL-1655 ----------------
// Modo padrão do módulo (GPIO, sem resistor de modo): TRIG/ECHO igual ao HC-SR04.
// Alimentação de 2,8 a 5,5 V e o ECHO sai na tensão de VCC: com VCC em 3,3 V o ECHO
// vai direto ao pino 13, sem divisor. (Se alimentar em 5 V, volte o divisor 1 kΩ/2 kΩ no ECHO.)
// ZONA CEGA DE ~20 cm: abaixo disso o sensor não enxerga a água.
// Caixa (medidas internas) 65,5 x 32,5 x 35 cm = 2,129 L por cm; 70 L = 32,9 cm de água.
// Sensor num suporte em pirâmide (paredes abrindo para baixo) acima da borda.
// Zero calibrado com a caixa VAZIA: o sensor mede 52,5 cm (a trena dava 57; vale o que o sensor mede).
// Litros por cm calibrados com 20 L medidos: 52,5 cm (vazia) -> 42,8 cm (20 L) = 2,062 L/cm.
// Caixa cheia (70 L) = 33,9 cm de água = ~18,6 cm do sensor, dentro da zona cega: mede até ~67 L.
#define AGUA_TRIG_PIN 12
#define AGUA_ECHO_PIN 13
const float CAIXA_COMPRIMENTO_CM = 65.5f;      // medidas INTERNAS
const float CAIXA_LARGURA_CM = 32.5f;
const float CAIXA_ALTURA_CM = 35.0f;
const float CAIXA_CAPACIDADE_L = 70.0f;        // capacidade útil (100%)
const float AGUA_LITROS_POR_CM = 20.0f / (52.5f - 42.8f); // CALIBRADO: litros colocados / cm que o sensor andou (2,062; as medidas internas davam 2,129)
const float AGUA_SENSOR_ATE_FUNDO_CM = 52.5f;  // CALIBRAR: "sensor mede" com a caixa VAZIA (zero)
// Leitura mais perto que isso não vale: zona cega do RCWL (~20 cm) ou, se o sensor estiver
// alto o bastante, mais perto que a caixa cheia (eco da tampa ou da borda do furo).
// Nunca pode virar "caixa cheia", senão a proteção da bomba não dispara.
const float AGUA_ZONA_CEGA_CM = 20.0f;
const float AGUA_DISTANCIA_CHEIA_CM = AGUA_SENSOR_ATE_FUNDO_CM - CAIXA_CAPACIDADE_L / AGUA_LITROS_POR_CM; // 18,6 cm
const float AGUA_DISTANCIA_MINIMA_CM = fmaxf(AGUA_ZONA_CEGA_CM, AGUA_DISTANCIA_CHEIA_CM - 2.0f);  // 20 cm (zona cega)
const float AGUA_DISTANCIA_MAXIMA_CM = AGUA_SENSOR_ATE_FUNDO_CM + 20.0f; // além disso é eco espúrio (parede, chão)
const unsigned long INTERVALO_AGUA_MS = 10000; // mede a cada 10 s
const int AGUA_PINGS = 5;                      // usa a mediana de 5 medições
const unsigned long AGUA_ENTRE_PINGS_MS = 100; // transdutor único "ressoa" mais: espera o eco anterior sumir
const unsigned long AGUA_TIMEOUT_US = 12000;   // ~2 m ida e volta; folga para o atraso do eco do RCWL sem travar o loop
const int AGUA_FALHAS_PARA_INVALIDAR = 3;      // ciclos seguidos sem eco até marcar "sem leitura"
#define AGUA_DIAGNOSTICO 1                     // 1 = mostra no serial as 5 medições brutas de cada ciclo (deixe 0 depois de instalar)
const float AGUA_PROTECAO_IRRIGACAO_PCT = 10.0f; // abaixo disso a irrigação desliga e fica bloqueada (bomba não roda a seco)

#define BOTAO_OLED_PIN 5
#define BOTAO_TRV_PIN 19

#define BUZZER 17

// NeoPixel: LED externo no Wokwi, LED RGB da placa no hardware.
#if WOKWI_SIMULATION
#define LED_PIN 4
#else
#define LED_PIN 48
#endif

// Troque para false se os relés ligarem invertidos.
#define RELE_ATIVO_EM_BAIXO true

int reles[8] = {42, 41, 40, 39, 38, 37, 36, 35};
// Placas com PSRAM Octal (ex.: N16R8) reservam GPIO35-37: remapeie se for o caso.

// ---------------- ÍNDICES DOS RELÉS ----------------
const int TOTAL_RELES = 8;           // índices 0-7
const int RELE_LUZ = 0;              // ver controlarLuz()
const int RELE_IRRIGACAO = 1;        // "Irrigacao" (pino 41)
const int RELE_VENTILADOR = 2;       // "Ventilador"
const int RELE_UMIDIFICADOR = 3;     // "Umidificador" (pino 39)
const int RELE_CIRCULACAO_AR = 4;    // "Circulacao de Ar" (pino 38): exaustores de entrada e de saída juntos
const int RELE_AQUECEDOR = 5;        // "Aquecedor" (pino 37)
const int RELE_ACESSO = 6;           // trava (pulso)
const int RELE_ENTRADA_AGUA = 7;     // "Entrada de Agua" (pino 35): válvula/bomba que enche a caixa (antes: Saída de Ar)
const int PRIMEIRO_RELE_MANUAL = 1;  // menor índice de relé "manual" (usado só como limite de segurança)
const int CONTROLE_MODO_CULTIVO = -1; // sentinela: item de menu "Modo Cultivo" (não é relé de verdade)
const int CONTROLE_LUZ_MANUAL = -2;   // sentinela: item de menu "Luz Manual" (override, não é relé de verdade)

// Relés exibidos no menu e no dashboard (luz e trava têm controle próprio).
const int RELES_MANUAIS[] = {RELE_IRRIGACAO, RELE_VENTILADOR, RELE_UMIDIFICADOR, RELE_CIRCULACAO_AR, RELE_AQUECEDOR, RELE_ENTRADA_AGUA};
const int TOTAL_RELES_MANUAIS = sizeof(RELES_MANUAIS) / sizeof(RELES_MANUAIS[0]);

// ---------------- DISPLAY OLED ----------------
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_RESET -1
#define SCREEN_ADDRESS 0x3C
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

// Painel com faixa amarela de 16px no topo.
const int OLED_ALTURA_CABECALHO = 16;                       // faixa amarela (linhas 0-15)
const int OLED_CONTEUDO_TOPO = OLED_ALTURA_CABECALHO + 2;    // margem de 2px após a costura

// ---------------- OBJETOS ----------------
RTC_DS1307 rtc;
#if WOKWI_SIMULATION
DHT dht(DHTPIN, DHTTYPE);
#else
Adafruit_SHT4x sht4 = Adafruit_SHT4x();
#endif
DHT dhtExterno(DHT_EXT_PIN, DHT_EXT_TYPE);
Adafruit_NeoPixel pixel(1, LED_PIN, NEO_GRB + NEO_KHZ800);

// ---------------- LED (cor = zona do VPD) ----------------
unsigned long tempoLED = 0; // efeito a cada 20ms
int brilho = 30;
int direcao = 5; // sentido do "respirar" (+ = aumentando, - = diminuindo)
const int LED_BRILHO_MIN = 30;  // nunca apaga de vez — sempre dá pra ver a cor
const int LED_BRILHO_MAX = 150;

// ---------------- CULTIVO ----------------
enum ModoCultivo { VEGETACAO, FLORACAO };
ModoCultivo modoAtual = VEGETACAO;

// Fotoperíodo: início configurável pelo dashboard, duração fixa (18/6 e 12/12).
const int DURACAO_LUZ_VEGETACAO_MIN = 18 * 60;
const int DURACAO_LUZ_FLORACAO_MIN = 12 * 60;
const int INICIO_LUZ_VEGETACAO_PADRAO_MIN = 16 * 60;
const int INICIO_LUZ_FLORACAO_PADRAO_MIN = 19 * 60;
int inicioLuzVegetacaoMin = INICIO_LUZ_VEGETACAO_PADRAO_MIN;
int inicioLuzFloracaoMin = INICIO_LUZ_FLORACAO_PADRAO_MIN;

// Override manual da luz: expira sozinho e o timer segue contando por baixo.
enum ModoControleLuz { LUZ_AUTOMATICA, LUZ_MANUAL_LIGADA, LUZ_MANUAL_DESLIGADA };
ModoControleLuz modoControleLuz = LUZ_AUTOMATICA;
unsigned long overrideLuzAte = 0;
const unsigned long DURACAO_OVERRIDE_LUZ_MS = 30UL * 60UL * 1000UL; // padrão, se o painel não enviar outra
int duracaoOverrideLuzMin = 30;  // 15, 30, 60 ou 120 (Configurações → Luz, salvo na flash e no RTC)
const int DURACAO_LUZ_MANUAL_MAX_MIN = 120;
unsigned long duracaoOverrideLuzMs() {
  return duracaoOverrideLuzMin > 0 ? (unsigned long)duracaoOverrideLuzMin * 60UL * 1000UL : DURACAO_OVERRIDE_LUZ_MS;
}

// ---------------- OLED / BOTÃO ----------------
// Clique curto: próxima tela/item. Clique longo: entra no menu/alterna item.
enum TelaOLED {
  TELA_PRINCIPAL,      // temperatura/umidade interna e externa
  TELA_CONFIGURACAO,    // menu com abas "Dispositivos" (relés) e "Status"
  TOTAL_TELAS_OLED
};

enum EstadoOLED {
  OLED_DESCANSO,   // tela de descanso
  OLED_MENU,       // aguardando clique longo
  OLED_EXIBINDO,   // exibindo uma TelaOLED
  OLED_MENSAGEM    // mensagem temporária centralizada (ex: "Modo: Floracao")
};

EstadoOLED estadoOLED = OLED_DESCANSO;
TelaOLED telaSelecionada = TELA_PRINCIPAL;
bool mensagemTemporariaAtiva = false;
unsigned long mensagemAte = 0;      // timestamp em que a mensagem temporária deve sumir
String linha1Mensagem = "";
bool atualizarOLED = true;          // "dirty flag": true = precisa redesenhar no próximo loop()
unsigned long oledVoltaDescansoEm = 0; // volta ao descanso (0 = desativado)
unsigned long ultimoRefreshPeriodicoOLED = 0; // ver INTERVALO_REFRESH_PERIODICO_MS, no loop()

// --- Debounce e detecção de clique curto/longo do botão físico ---
bool ultimoEstadoBotao = HIGH;
bool estadoEstavelBotaoOLED = HIGH;
bool botaoPressionado = false;
unsigned long botaoMudouEm = 0;
unsigned long botaoPressionadoEm = 0;
const unsigned long DEBOUNCE_BOTAO_MS = 50;    // ignora oscilações do contato mecânico abaixo disso
const unsigned long PRESSAO_LONGA_MS = 1200;   // acima disso, conta como "clique longo"
const unsigned long TEMPO_EXIBICAO_OLED_MS = 15000; // tempo de inatividade até voltar pra tela de descanso
const unsigned long INTERVALO_REFRESH_PERIODICO_MS = 1000; // redesenho periódico
const unsigned long INTERVALO_ANIMACAO_DESCANSO_MS = 60;   // ~16 fps para a animação sol/lua
unsigned long ultimoFrameAnimacaoDescanso = 0;
int releSelecionadoControle = CONTROLE_MODO_CULTIVO; // item atualmente destacado no menu de configuração

// ---------------- SENSOR DE AR (DHT22 no Wokwi / SHT40 no hardware) ----------------
float tempAtual = NAN;
float umidAtual = NAN;
unsigned long ultimoDHT = 0;
const unsigned long INTERVALO_DHT_MS = 2000; // intervalo mínimo recomendado p/ DHT22; SHT40 aceita mais rápido
// Leituras seguidas com falha até marcar "sem leitura" (5 x 2 s = 10 s). Antes o último valor ficava
// valendo para sempre: com o sensor parado, o clima e o aquecedor noturno seguiam um VPD congelado
// e as travas de segurança (temperatura, umidade, "sem sensor") nunca disparavam.
const int AR_FALHAS_PARA_INVALIDAR = 5;
const int AR_FALHAS_PARA_REINICIAR_SENSOR = 15;  // a cada 30 s sem leitura tenta iniciar o SHT40 de novo
int arFalhas = 0;
bool pulsoSensorAtivo = false;      // indicador visual de "sensor vivo" (bolinha ao lado de "Interna", na TELA_PRINCIPAL)
unsigned long pulsoSensorAte = 0;
const unsigned long DURACAO_PULSO_SENSOR_MS = 300; // por quanto tempo o pulso fica visível a cada leitura

// ---------------- SENSOR EXTERNO (DHT) ----------------
float tempExterna = NAN;
float umidExterna = NAN;
unsigned long ultimoDHTExterno = 0;
const unsigned long INTERVALO_DHT_EXTERNO_MS = 2000; // seguro tanto para DHT11 (>=1s) quanto DHT22 (>=2s)
bool pulsoSensorExternoAtivo = false;
unsigned long pulsoSensorExternoAte = 0;

// ---------------- SOLO ----------------
int soloMv = 0;          // leitura em mV (útil p/ calibrar)
int soloPercentual = 0;  // 0 = seco, 100 = encharcado, já calibrado
bool soloValido = false; // false = sensor sem leitura (solto/sem alimentação); envia null ao servidor
int soloFalhas = 0;

// Caixa d'água (NAN = sem leitura)
float aguaDistanciaCm = NAN;
float aguaNivelCm = NAN;
float aguaLitros = NAN;
float aguaPercentual = NAN;
float pingsAgua[AGUA_PINGS];
int pingsAguaFeitos = 0;
int aguaFalhas = 0;
unsigned long ultimoCicloAguaEm = 0;
unsigned long ultimoPingAguaEm = 0;
unsigned long ultimoSolo = 0;
const unsigned long INTERVALO_SOLO_MS = 1000;
bool pulsoSensorSoloAtivo = false;  // indicador visual de "sensor vivo" (bolinha ao lado de "Solo", na TELA_PRINCIPAL)
unsigned long pulsoSensorSoloAte = 0;

// ---------------- BUZZER (não bloqueante) ----------------
bool buzzerLigado = false;
unsigned long buzzerDesligaEm = 0;

// ---------------- ACESSO (trava, pulso) ----------------
bool acessoAtivo = false;
unsigned long acessoDesligaEm = 0;

// ---------------- STATUS (conectividade e sincronismo) ----------------
bool rtcDisponivel = false;             // RTC DS1307 detectado no I2C
bool rtcPerdeuHora = false;             // RTC estava parado ao ligar (sem bateria): hora não confiável até o NTP
#if !WOKWI_SIMULATION
bool sht40Disponivel = false;           // SHT40 detectado (hardware)
#endif
bool wifiConectado = false;
bool horaSincronizada = false;          // NTP sincronizado desde o boot
unsigned long ultimaTentativaWiFi = 0;
unsigned long wifiDesconectadoDesde = 0;
unsigned long ultimaTentativaNTP = 0;
unsigned long ultimaInteracaoMenuEm = 0;      // marca a última interação local com o menu do OLED

// ---------------- ESTADO DOS RELÉS (escrito só por acionarRele()) ----------------
bool estadoReles[TOTAL_RELES] = {false, false, false, false, false, false, false, false};

// ---------------- PROTÓTIPOS ----------------
void beep(unsigned long tempo = 200);
void avancarReleControle();
void alternarReleSelecionado();
void alternarModoCultivo();
void alternarModoControleLuz();
bool telaInterativa(TelaOLED tela);
TelaOLED proximaTelaOLED(TelaOLED telaAtualBase);
void abrirTelaRapidaOLED();
void avancarNavegacaoOLED();
const char* nomeReleControle(int indiceRele);
bool conectarWiFi();
void atualizarConexaoWiFi();
String obterTimestampAtual();
void registrarEventoModo(const char* estadoModo, const char* origem = "sistema");
void registrarEventoAcesso(const char* origem, const char* resultado);
void registrarEventoRele(int indiceRele, bool ligado, const char* origem);
bool enviarJsonHostinger(const char* endpoint, const String& payload);
void enviarLeituraHostinger();
void atualizarEnvioLeituraHostinger();
void enfileirarComandoHostinger(const char* tipo, const char* alvo, const String& valor, const char* origem);
void atualizarFilaComandosHostinger();
String valorJsonFloat(float valor, int casas);
String escaparJson(const String& valor);
float calcularVPD(float tempC, float umidPercent);
uint32_t corParaVPD(float vpd);
void atualizarLEDVPD();
void aplicarComandoRele(int indiceRele, int valor);
void acionarRele(int numero, bool ligado);
bool entradaAguaBloqueada();
const char* motivoBloqueioEntradaAgua();
void pausarClimaDoRele(int indiceRele, const char* origem);
bool luzDeveEstarLigada(const DateTime& now);
bool horaConfiavel();
void definirModoCultivoRemoto(ModoCultivo novoModo);
void definirModoControleLuzRemoto(ModoControleLuz novoModo);
void liberarAcessoRemoto();
DateTime obterAgora();
String tempoRestante(const DateTime& now);
String tempoRestanteOverrideLuz();
void salvarEstadoNaMemoria();
void restaurarEstadoDaMemoria();
void salvarFotoperiodoNaMemoria();
void restaurarFotoperiodoDaMemoria();
void registrarEventoFotoperiodo(ModoCultivo modo, const char* origem);
void definirFotoperiodoRemoto(ModoCultivo modo, int inicioMin);
void mensagemInicializacao(const String& linha1, const String& linha2 = "");
void atualizarComandosPendentesHostinger();
void aplicarComandoRemotoWeb(const String& tipo, const String& alvo, const String& valor);
int requisicaoHttps(const char* endpoint, const String* corpo, bool comChave, String* resposta);
void avisarOLEDPelaRede(const char* texto);
String montarJsonEstado();
void mostrarMensagemTemporaria(const String& linha1, unsigned long duracaoMs);

// ---------------- VPD ----------------
// VPD (kPa) = 0.6108 * e^(17.27*T/(T+237.3)) * (1 - UR/100)
float calcularVPD(float tempC, float umidPercent) {
  float svp = 0.6108 * exp((17.27 * tempC) / (tempC + 237.3));
  return svp * (1.0 - umidPercent / 100.0);
}

// Zonas: <0.4 muito úmido | 0.4-0.8 propagação | 0.8-1.2 veg tardio/flora inicial
//        | 1.2-1.6 flora | >1.6 muito seco
uint32_t corParaVPD(float vpd) {
  if (vpd < 0.4) {
    return pixel.Color(171, 0, 37);     // rosa fraco #AB0025 — muito úmido
  } else if (vpd < 0.8) {
    return pixel.Color(254, 105, 255);  // rosa forte #FE69FF — propagação/veg inicial
  } else if (vpd < 1.2) {
    return pixel.Color(14, 173, 49);    // verde #0EAD31 — fim de veg / início de flora
  } else if (vpd < 1.6) {
    return pixel.Color(219, 203, 15);   // laranja #DBCB0F — flora média/tardia
  } else {
    return pixel.Color(171, 0, 37);     // rosa fraco #AB0025 — muito seco
  }
}

// Cor pela zona do VPD com efeito de respiração (~50Hz).
void atualizarLEDVPD() {
  if (millis() - tempoLED < 20) return;
  tempoLED = millis();

  brilho += direcao;
  if (brilho >= LED_BRILHO_MAX) {
    brilho = LED_BRILHO_MAX;
    direcao = -5;
  }
  if (brilho <= LED_BRILHO_MIN) {
    brilho = LED_BRILHO_MIN;
    direcao = 5;
  }

  if (isnan(tempAtual) || isnan(umidAtual)) {
    // Sem leitura ainda: branco fraco.
    uint8_t nivel = brilho / 3;
    pixel.setPixelColor(0, pixel.Color(nivel, nivel, nivel));
  } else {
    uint32_t corBase = corParaVPD(calcularVPD(tempAtual, umidAtual));
    uint8_t rBase = (corBase >> 16) & 0xFF;
    uint8_t gBase = (corBase >> 8) & 0xFF;
    uint8_t bBase = corBase & 0xFF;
    uint8_t r = (uint16_t)rBase * brilho / LED_BRILHO_MAX;
    uint8_t g = (uint16_t)gBase * brilho / LED_BRILHO_MAX;
    uint8_t b = (uint16_t)bBase * brilho / LED_BRILHO_MAX;
    pixel.setPixelColor(0, pixel.Color(r, g, b));
  }

  pixel.show();
}

// Proteção da bomba: com a caixa abaixo de 10% a irrigação não liga. Sem leitura do sensor, não bloqueia.
bool irrigacaoBloqueadaPelaAgua() {
  return !isnan(aguaPercentual) && aguaPercentual < AGUA_PROTECAO_IRRIGACAO_PCT;
}

// Comando de relé vindo do dashboard; ignora se o estado já é o pedido.
void aplicarComandoRele(int indiceRele, int valor) {
  bool novoEstado = valor == 1;
  if (indiceRele == RELE_IRRIGACAO && novoEstado && irrigacaoBloqueadaPelaAgua()) {
    // Recusa e confirma ao painel que a irrigação continua desligada.
    registrarEventoRele(RELE_IRRIGACAO, false, "bloqueio_agua");
    Serial.println("Irrigacao bloqueada: caixa d'agua abaixo de 10%");
    return;
  }
  if (indiceRele == RELE_ENTRADA_AGUA && novoEstado && entradaAguaBloqueada()) {
    // Caixa no máximo ou sem leitura do sensor: não abre (não saberia quando parar).
    registrarEventoRele(RELE_ENTRADA_AGUA, false, "bloqueio_caixa");
    Serial.printf("Entrada de agua bloqueada: %s\n", motivoBloqueioEntradaAgua());
    return;
  }
  pausarClimaDoRele(indiceRele, "web"); // comando manual tem prioridade sobre o clima por VPD
  if (estadoReles[indiceRele] == novoEstado) return;

  acionarRele(indiceRele, novoEstado);
  registrarEventoRele(indiceRele, novoEstado, "web");
  salvarEstadoNaMemoria();
  atualizarOLED = true;
}

// =========================================================================
//                              OLED - SSD1306
// =========================================================================

// Mensagem centralizada por duracaoMs; depois volta à tela de descanso.
void mostrarMensagemTemporaria(const String& linha1, unsigned long duracaoMs) {
  estadoOLED = OLED_MENSAGEM;
  linha1Mensagem = linha1;
  mensagemTemporariaAtiva = true;
  mensagemAte = millis() + duracaoMs;
  oledVoltaDescansoEm = mensagemAte;
  atualizarOLED = true;
}

// Fecha a mensagem temporária quando o tempo expira (chamada a cada loop()).
void atualizarMensagemTemporaria() {
  if (mensagemTemporariaAtiva && prazoVencido(mensagemAte)) {
    mensagemTemporariaAtiva = false;
    atualizarOLED = true;
  }
}

bool telaInterativa(TelaOLED tela) {
  return tela == TELA_CONFIGURACAO;
}

TelaOLED proximaTelaOLED(TelaOLED telaAtualBase) {
  int proximaTela = static_cast<int>(telaAtualBase) + 1;
  if (proximaTela >= TOTAL_TELAS_OLED) {
    proximaTela = 0;
  }
  return static_cast<TelaOLED>(proximaTela);
}

void abrirTelaRapidaOLED() {
  telaSelecionada = TELA_PRINCIPAL;
  estadoOLED = OLED_EXIBINDO;
  oledVoltaDescansoEm = millis() + TEMPO_EXIBICAO_OLED_MS;
  ultimaInteracaoMenuEm = millis();
  atualizarOLED = true;
}

// Clique longo no menu: abre a lista de dispositivos no primeiro item.
void selecionarTelaOLED() {
  estadoOLED = OLED_EXIBINDO;
  if (telaSelecionada == TELA_CONFIGURACAO) {
    releSelecionadoControle = CONTROLE_MODO_CULTIVO;
  }
  oledVoltaDescansoEm = millis() + TEMPO_EXIBICAO_OLED_MS;
  ultimaInteracaoMenuEm = millis();
  atualizarOLED = true;
}

// Volta à tela de descanso após o tempo sem interação.
void atualizarTimeoutOLED() {
  if (estadoOLED != OLED_DESCANSO && oledVoltaDescansoEm != 0 && prazoVencido(oledVoltaDescansoEm)) {
    estadoOLED = OLED_DESCANSO;
    mensagemTemporariaAtiva = false;
    oledVoltaDescansoEm = 0;
    atualizarOLED = true;
  }
}

// Telas interativas param em OLED_MENU aguardando clique longo.
void avancarNavegacaoOLED() {
  telaSelecionada = proximaTelaOLED(telaSelecionada);
  estadoOLED = telaInterativa(telaSelecionada) ? OLED_MENU : OLED_EXIBINDO;
  oledVoltaDescansoEm = millis() + TEMPO_EXIBICAO_OLED_MS;
  ultimaInteracaoMenuEm = millis();
  atualizarOLED = true;
}

// Clique curto: acorda o display, alterna Informações/Configurações ou avança item.
void tratarCliqueCurtoBotaoOLED() {
  if (estadoOLED == OLED_DESCANSO) {
    abrirTelaRapidaOLED();
    return;
  }

  if (estadoOLED == OLED_EXIBINDO && telaSelecionada == TELA_CONFIGURACAO) {
    avancarReleControle();
    return;
  }

  if (estadoOLED == OLED_EXIBINDO || estadoOLED == OLED_MENU) {
    avancarNavegacaoOLED();
  }
}

// Debounce + diferencia clique curto de longo.
void atualizarBotaoOLED() {
  bool leitura = digitalRead(BOTAO_OLED_PIN);

  if (leitura != ultimoEstadoBotao) {
    botaoMudouEm = millis();
    ultimoEstadoBotao = leitura;
  }

  if (millis() - botaoMudouEm < DEBOUNCE_BOTAO_MS) {
    return;
  }

  if (leitura == estadoEstavelBotaoOLED) {
    return;
  }

  estadoEstavelBotaoOLED = leitura;
  ultimaInteracaoMenuEm = millis();

  if (estadoEstavelBotaoOLED == LOW) {
    botaoPressionado = true;
    botaoPressionadoEm = millis();
    return;
  }

  if (botaoPressionado) {
    unsigned long tempoPressionado = millis() - botaoPressionadoEm;
    botaoPressionado = false;

    if (tempoPressionado >= PRESSAO_LONGA_MS && estadoOLED == OLED_MENU) {
      beep(80);
      selecionarTelaOLED();
    } else if (tempoPressionado >= PRESSAO_LONGA_MS &&
               estadoOLED == OLED_EXIBINDO &&
               telaSelecionada == TELA_CONFIGURACAO) {
      beep(80);
      alternarReleSelecionado();
    } else if (tempoPressionado >= DEBOUNCE_BOTAO_MS) {
      beep(80);
      tratarCliqueCurtoBotaoOLED();
    }
  }
}

// ---------- desenho: primitivas auxiliares ----------

// Ícone de WiFi desenhado pixel a pixel (vazio quando desconectado).
void desenharIconeConexao(int x, int y) {
  if (!wifiConectado) return;

  int cx = x + 4; // centro horizontal do ícone
  int cy = y + 7; // "base" do leque (pontinho fica aqui)

  // Pontinho central
  display.drawPixel(cx, cy, SSD1306_WHITE);

  // Arco interno
  display.drawPixel(cx - 2, cy - 2, SSD1306_WHITE);
  display.drawPixel(cx - 1, cy - 3, SSD1306_WHITE);
  display.drawPixel(cx,     cy - 3, SSD1306_WHITE);
  display.drawPixel(cx + 1, cy - 3, SSD1306_WHITE);
  display.drawPixel(cx + 2, cy - 2, SSD1306_WHITE);

  // Arco externo
  display.drawPixel(cx - 5, cy - 3, SSD1306_WHITE);
  display.drawPixel(cx - 4, cy - 4, SSD1306_WHITE);
  display.drawPixel(cx - 3, cy - 5, SSD1306_WHITE);
  display.drawPixel(cx - 2, cy - 6, SSD1306_WHITE);
  display.drawPixel(cx - 1, cy - 6, SSD1306_WHITE);
  display.drawPixel(cx,     cy - 6, SSD1306_WHITE);
  display.drawPixel(cx + 1, cy - 6, SSD1306_WHITE);
  display.drawPixel(cx + 2, cy - 6, SSD1306_WHITE);
  display.drawPixel(cx + 3, cy - 5, SSD1306_WHITE);
  display.drawPixel(cx + 4, cy - 4, SSD1306_WHITE);
  display.drawPixel(cx + 5, cy - 3, SSD1306_WHITE);
}

// Cabeçalho comum: título, hora, modo (V/F) e WiFi; ocupa a faixa amarela.
void desenharCabecalho(const DateTime& now, const char* titulo) {
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  // Texto e ícone centralizados verticalmente dentro da faixa amarela (0-15)
  const int y = 4;

  display.setCursor(0, y);
  display.print(titulo);

  char buf[12];
  snprintf(buf, sizeof(buf), "%02d:%02d", now.hour(), now.minute());
  display.setCursor(SCREEN_WIDTH - 57, y);
  display.print(buf);

  // Modo de cultivo abreviado: V = vegetativo, F = floração.
  display.setCursor(SCREEN_WIDTH - 24, y);
  display.print(modoAtual == VEGETACAO ? "V" : "F");

  desenharIconeConexao(SCREEN_WIDTH - 13, y);

  // Separador exatamente na costura entre a faixa amarela e a azul
  display.drawFastHLine(0, OLED_ALTURA_CABECALHO - 1, SCREEN_WIDTH, SSD1306_WHITE);
}

// Formato BR (vírgula); "--,-" se NAN.
String formatarTemperatura(float valor) {
  if (isnan(valor)) return "--,-";

  char buffer[10];
  dtostrf(valor, 4, 1, buffer);
  String texto = String(buffer);
  texto.trim();
  texto.replace(".", ",");
  return texto;
}

// Formato BR, 2 casas; "--" se NAN.
String formatarVPD(float valor) {
  if (isnan(valor)) return "--";

  char buffer[10];
  dtostrf(valor, 4, 2, buffer);
  String texto = String(buffer);
  texto.trim();
  texto.replace(".", ",");
  return texto;
}

// Texto curto do rodapé da tela principal ("45%" ou "--" sem leitura).
String textoPercentual(bool valido, float valor) {
  if (!valido || isnan(valor)) return "--";
  return String((int)roundf(valor)) + "%";
}

// ---------- tela principal: interna x externa + linha do solo ----------
// Rótulos curtos ("T:"/"U:") para caber em colunas de ~62px.
void desenharConteudoPrincipal() {
  const int xDivisor = 64;              // linha vertical central
  const int xColunaExterna = xDivisor + 4;
  const int yDivisorSala = OLED_CONTEUDO_TOPO + 29;

  display.setTextSize(1);

  // --- Linha 1: nome de cada sensor + indicador de "sensor vivo" ---
  int yLabel = OLED_CONTEUDO_TOPO;
  int dotInternaX = 3;
  int dotInternaY = yLabel + 3;
  if (pulsoSensorAtivo) {
    display.fillCircle(dotInternaX, dotInternaY, 3, SSD1306_WHITE);
  } else {
    display.drawCircle(dotInternaX, dotInternaY, 3, SSD1306_WHITE);
  }
  display.setCursor(dotInternaX + 6, yLabel);
  display.print("Interna");

  int dotExternaX = xColunaExterna + 3;
  int dotExternaY = yLabel + 3;
  if (pulsoSensorExternoAtivo) {
    display.fillCircle(dotExternaX, dotExternaY, 3, SSD1306_WHITE);
  } else {
    display.drawCircle(dotExternaX, dotExternaY, 3, SSD1306_WHITE);
  }
  display.setCursor(dotExternaX + 6, yLabel);
  display.print("Externa");

  // --- Linha 2: temperatura ---
  int yTemp = yLabel + 10;
  display.setCursor(0, yTemp);
  display.print("T: ");
  display.print(formatarTemperatura(tempAtual));
  display.write(248); // símbolo de grau
  display.print("C");

  display.setCursor(xColunaExterna, yTemp);
  display.print("T: ");
  display.print(formatarTemperatura(tempExterna));
  display.write(248);
  display.print("C");

  // --- Linha 3: umidade ---
  int yUmid = yTemp + 10;
  display.setCursor(0, yUmid);
  display.print("U: ");
  if (isnan(umidAtual)) {
    display.print("--");
  } else {
    display.print(umidAtual, 0);
  }
  display.print("%");

  display.setCursor(xColunaExterna, yUmid);
  display.print("U: ");
  if (isnan(umidExterna)) {
    display.print("--");
  } else {
    display.print(umidExterna, 0);
  }
  display.print("%");

  // --- Separador horizontal antes da linha final ---
  display.drawFastHLine(0, yDivisorSala, SCREEN_WIDTH, SSD1306_WHITE);

  // --- Última linha: status do solo ---
  int ySala = yDivisorSala + 3;
  int dotSoloX = 3;
  int dotSoloY = ySala + 3;
  if (pulsoSensorSoloAtivo) {
    display.fillCircle(dotSoloX, dotSoloY, 3, SSD1306_WHITE);
  } else {
    display.drawCircle(dotSoloX, dotSoloY, 3, SSD1306_WHITE);
  }
  display.setCursor(dotSoloX + 6, ySala);
  display.print("Solo ");
  display.print(textoPercentual(soloValido, soloPercentual));

  // --- Caixa d'água no mesmo rodapé, coluna da direita ---
  display.setCursor(xColunaExterna, ySala);
  display.print("Agua ");
  display.print(textoPercentual(!isnan(aguaPercentual), aguaPercentual));

  // --- Separador vertical (não desce até a linha do solo) ---
  display.drawFastVLine(xDivisor, OLED_CONTEUDO_TOPO - 1, yDivisorSala - (OLED_CONTEUDO_TOPO - 1), SSD1306_WHITE);
}

// ---------- tela de configuração ----------
// Índice do item no menu -> código em releSelecionadoControle (CONTROLE_* ou relé).
int itemIndexParaRele(int indiceItem) {
  if (indiceItem == 0) return CONTROLE_MODO_CULTIVO;
  if (indiceItem == 1) return CONTROLE_LUZ_MANUAL;
  int posManual = indiceItem - 2;
  if (posManual < 0 || posManual >= TOTAL_RELES_MANUAIS) return CONTROLE_MODO_CULTIVO; // segurança
  return RELES_MANUAIS[posManual];
}

// Inverso de itemIndexParaRele().
int releParaItemIndex(int releCodigo) {
  for (int i = 0; i < TOTAL_RELES_MANUAIS; i++) {
    if (RELES_MANUAIS[i] == releCodigo) {
      return i + 2;
    }
  }
  return 0; // fallback
}

// Texto curto do estado do override de luz, usado no menu de configuração.
const char* textoModoControleLuz() {
  switch (modoControleLuz) {
    case LUZ_MANUAL_LIGADA: return "ON";
    case LUZ_MANUAL_DESLIGADA: return "OFF";
    case LUZ_AUTOMATICA:
    default: return "Auto";
  }
}

// Legenda "Dispositivos | Status" no topo da lista.
const int OLED_CABECALHO_TABELA_ALTURA = 10;
const int OLED_CABECALHO_TABELA_DIVISOR_X = 82;

void desenharCabecalhoTabela(bool mostrarSeta) {
  const int yTopo = OLED_CONTEUDO_TOPO;
  const int yBase = yTopo + OLED_CABECALHO_TABELA_ALTURA;

  display.drawFastHLine(0, yBase, SCREEN_WIDTH, SSD1306_WHITE);
  display.drawFastVLine(OLED_CABECALHO_TABELA_DIVISOR_X, yTopo, yBase - yTopo, SSD1306_WHITE);

  display.setCursor(2, yTopo + 1);
  display.print(mostrarSeta ? ">Dispositivos" : " Dispositivos");

  display.setCursor(OLED_CABECALHO_TABELA_DIVISOR_X + 3, yTopo + 1);
  display.print(" Status");
}

// Lista rolável centrada no item selecionado.
void desenharConteudoConfiguracao() {
  desenharCabecalhoTabela(false);

  const int totalItens = 2 + TOTAL_RELES_MANUAIS; // modo de cultivo + luz manual + relés manuais
  const int visiveis = 4;
  const int yListaTopo = OLED_CONTEUDO_TOPO + OLED_CABECALHO_TABELA_ALTURA + 2;

  int indiceAtual;
  if (releSelecionadoControle == CONTROLE_MODO_CULTIVO) {
    indiceAtual = 0;
  } else if (releSelecionadoControle == CONTROLE_LUZ_MANUAL) {
    indiceAtual = 1;
  } else {
    indiceAtual = releParaItemIndex(releSelecionadoControle);
  }

  int inicio = indiceAtual - visiveis / 2;
  if (inicio < 0) inicio = 0;
  if (inicio > totalItens - visiveis) inicio = totalItens - visiveis;
  if (inicio < 0) inicio = 0;

  display.setTextSize(1);
  for (int linha = 0; linha < visiveis && (inicio + linha) < totalItens; linha++) {
    int idx = inicio + linha;
    int releIdx = itemIndexParaRele(idx);
    int y = yListaTopo + linha * 8;

    display.setCursor(0, y);
    display.print(idx == indiceAtual ? ">" : " ");

    if (releIdx == CONTROLE_MODO_CULTIVO) {
      display.print("Modo Cultivo");
      display.setCursor(SCREEN_WIDTH - 34, y);
      display.print(modoAtual == VEGETACAO ? "Vega" : "Flora");
    } else if (releIdx == CONTROLE_LUZ_MANUAL) {
      display.print("Luz Manual");
      display.setCursor(SCREEN_WIDTH - 28, y);
      display.print(textoModoControleLuz());
    } else {
      display.print(nomeReleControle(releIdx));
      display.setCursor(SCREEN_WIDTH - 22, y);
      display.print(estadoReles[releIdx] ? "ON" : "OFF");
    }
  }
}

// ---------- confirmação para abrir a configuração ----------
void desenharMenuOLED() {
  display.setTextSize(1);

  desenharCabecalhoTabela(true);

  const int yCaixaBase = OLED_CONTEUDO_TOPO + OLED_CABECALHO_TABELA_ALTURA;

  // Instrução, centralizada, abaixo da caixa
  const char* linha1 = "Segure";
  int16_t x1, y1;
  uint16_t w, h;
  display.getTextBounds(linha1, 0, 0, &x1, &y1, &w, &h);
  display.setCursor((SCREEN_WIDTH - (int)w) / 2, yCaixaBase + 12);
  display.print(linha1);

  const char* linha2 = "Para Abrir.";
  display.getTextBounds(linha2, 0, 0, &x1, &y1, &w, &h);
  display.setCursor((SCREEN_WIDTH - (int)w) / 2, yCaixaBase + 24);
  display.print(linha2);
}

// ---------- mensagem temporária (centralizada) ----------
void desenharMensagem() {
  display.setTextSize(1);
  int16_t x1, y1;
  uint16_t w, h;
  display.getTextBounds(linha1Mensagem, 0, 0, &x1, &y1, &w, &h);
  int centroY = OLED_CONTEUDO_TOPO + ((SCREEN_HEIGHT - OLED_CONTEUDO_TOPO) - (int)h) / 2;
  display.setCursor((SCREEN_WIDTH - (int)w) / 2, centroY);
  display.print(linha1Mensagem);
}

// ---------- tela de descanso: dados + sol/lua animados ----------
// A fonte padrão não tem acentos: textos do OLED sem acentuação; ° = char 248.

// Posição do ícone de sol/lua, na coluna direita, ao lado dos dados
const int OLED_DESCANSO_ICONE_CX = 104;
const int OLED_DESCANSO_ICONE_CY = 34;

// Luz ligada: sol pulsando com raios girando.
void desenharSol(int cx, int cy) {
  int r = 6;

  float t = millis() / 1000.0;

  float pulso = (sin(t * 2.0) + 1.0) / 2.0; // 0..1
  int raioNucleo = r + (int)(pulso * 2.0);

  display.fillCircle(cx, cy, raioNucleo, SSD1306_WHITE);

  float rotacao = t * 0.9;
  for (int i = 0; i < 8; i++) {
    float ang = rotacao + i * (PI / 4.0);
    float variacao = (sin(t * 3.0 + i) + 1.0) / 2.0; // 0..1, defasado por raio
    int comprimento = 2 + (int)(variacao * 3.0);

    int x1 = cx + cos(ang) * (raioNucleo + 2);
    int y1 = cy + sin(ang) * (raioNucleo + 2);
    int x2 = cx + cos(ang) * (raioNucleo + 2 + comprimento);
    int y2 = cy + sin(ang) * (raioNucleo + 2 + comprimento);
    display.drawLine(x1, y1, x2, y2, SSD1306_WHITE);
  }
}

// Luz desligada: lua flutuando.
void desenharLua(int cx, int cy) {
  int r = 9;

  float t = millis() / 1000.0;
  int deslocY = (int)(sin(t * 0.8) * 1.5);

  display.fillCircle(cx, cy + deslocY, r, SSD1306_WHITE);
  display.fillCircle(cx + 5, cy - 3 + deslocY, r - 3, SSD1306_BLACK);
}

void desenharTelaDescanso(const DateTime& now) {
  desenharCabecalho(now, "Cultivo");

  // --- Coluna de dados (esquerda) ---
  const int xDados = 0;
  const int espacoLinha = 11;
  int y = OLED_CONTEUDO_TOPO;

  display.setTextSize(1);

  display.setCursor(xDados, y);
  display.print("T: ");
  display.print(formatarTemperatura(tempAtual));
  // Grau 2px acima da linha do texto.
  int16_t grauX = display.getCursorX();
  int16_t grauY = display.getCursorY();
  display.setCursor(grauX, grauY - 2);
  display.write(248); // símbolo de grau
  display.setCursor(grauX + 6, grauY);
  display.print("C");
  y += espacoLinha;

  display.setCursor(xDados, y);
  display.print("U: ");
  if (isnan(umidAtual)) {
    display.print("--");
  } else {
    display.print(umidAtual, 0);
  }
  display.print("%");
  y += espacoLinha;

  display.setCursor(xDados, y);
  display.print("VPD: ");
  display.print(formatarVPD(calcularVPD(tempAtual, umidAtual)));
  y += espacoLinha;

  display.setCursor(xDados, y);
  display.print("S:");
  display.print(textoPercentual(soloValido, soloPercentual));
  display.print(" A:");  // caixa d'água
  display.print(textoPercentual(!isnan(aguaPercentual), aguaPercentual));

  // --- Ícone (direita): sol ou lua, conforme o estado real do relé de luz ---
  if (estadoReles[RELE_LUZ]) {
    desenharSol(OLED_DESCANSO_ICONE_CX, OLED_DESCANSO_ICONE_CY);
  } else {
    desenharLua(OLED_DESCANSO_ICONE_CX, OLED_DESCANSO_ICONE_CY);
  }

  // Tempo até a próxima troca da luz, ou do override manual ("LM: HHhMMm").
  String restante;
  if (modoControleLuz != LUZ_AUTOMATICA) {
    restante = "LM: " + tempoRestanteOverrideLuz();
  } else {
    restante = tempoRestante(now);
  }
  int16_t rx1, ry1;
  uint16_t rw, rh;
  display.getTextBounds(restante, 0, 0, &rx1, &ry1, &rw, &rh);
  int xTexto = OLED_DESCANSO_ICONE_CX - (int)rw / 2;
  if (xTexto + (int)rw > SCREEN_WIDTH - 1) {
    xTexto = SCREEN_WIDTH - 1 - (int)rw;
  }
  if (xTexto < 0) {
    xTexto = 0;
  }
  display.setCursor(xTexto, 54);
  display.print(restante);
}

// ---------- renderização ----------
// Único ponto que chama display.display(); só redesenha se atualizarOLED.
void renderizarOLED(const DateTime& now) {
  if (!atualizarOLED) return;
  atualizarOLED = false;

  display.clearDisplay();

  if (estadoOLED == OLED_DESCANSO) {
    desenharTelaDescanso(now);
    display.display();
    return;
  }

  const char* titulo = "CULTIVO";
  if (estadoOLED == OLED_EXIBINDO && telaSelecionada == TELA_PRINCIPAL) {
    titulo = "Informacoes";
  } else if (telaSelecionada == TELA_CONFIGURACAO) {
    titulo = "Config";
  }

  desenharCabecalho(now, titulo);

  switch (estadoOLED) {
    case OLED_MENSAGEM:
      desenharMensagem();
      break;
    case OLED_MENU:
      desenharMenuOLED();
      break;
    case OLED_EXIBINDO:
      switch (telaSelecionada) {
        case TELA_PRINCIPAL:
          desenharConteudoPrincipal();
          break;
        case TELA_CONFIGURACAO:
          desenharConteudoConfiguracao();
          break;
        default:
          break;
      }
      break;
    default:
      break;
  }

  display.display();
}

// =========================================================================

// ---------------- BUZZER ----------------
void beep(unsigned long tempo) {
  digitalWrite(BUZZER, HIGH);
  buzzerLigado = true;
  buzzerDesligaEm = millis() + tempo;
}

void atualizarBuzzer() {
  if (buzzerLigado && prazoVencido(buzzerDesligaEm)) {
    digitalWrite(BUZZER, LOW);
    buzzerLigado = false;
  }
}

// ---------------- RELÉS ----------------
// Único ponto que escreve nos pinos de relé (mantém estadoReles[] em sincronia).
void acionarRele(int numero, bool ligado) {
  estadoReles[numero] = ligado;
  int nivelAtivo = RELE_ATIVO_EM_BAIXO ? LOW : HIGH;
  int nivelInativo = RELE_ATIVO_EM_BAIXO ? HIGH : LOW;
  digitalWrite(reles[numero], ligado ? nivelAtivo : nivelInativo);
}

// Ciclo do menu: Modo Cultivo -> Luz Manual -> relés de RELES_MANUAIS.
void avancarReleControle() {
  if (releSelecionadoControle == CONTROLE_MODO_CULTIVO) {
    releSelecionadoControle = CONTROLE_LUZ_MANUAL;
  } else if (releSelecionadoControle == CONTROLE_LUZ_MANUAL) {
    releSelecionadoControle = RELES_MANUAIS[0];
  } else {
    int posAtual = releParaItemIndex(releSelecionadoControle) - 2;
    if (posAtual + 1 >= TOTAL_RELES_MANUAIS) {
      releSelecionadoControle = CONTROLE_MODO_CULTIVO;
    } else {
      releSelecionadoControle = RELES_MANUAIS[posAtual + 1];
    }
  }
  oledVoltaDescansoEm = millis() + TEMPO_EXIBICAO_OLED_MS;
  ultimaInteracaoMenuEm = millis();
  atualizarOLED = true;
}

// Clique longo: alterna o item selecionado (modo, luz ou relé).
void alternarReleSelecionado() {
  if (releSelecionadoControle == CONTROLE_MODO_CULTIVO) {
    alternarModoCultivo();
    return;
  }

  if (releSelecionadoControle == CONTROLE_LUZ_MANUAL) {
    alternarModoControleLuz();
    return;
  }

  if (releSelecionadoControle < PRIMEIRO_RELE_MANUAL || releSelecionadoControle >= TOTAL_RELES) {
    return;
  }

  bool novoEstado = !estadoReles[releSelecionadoControle];
  if (releSelecionadoControle == RELE_IRRIGACAO && novoEstado && irrigacaoBloqueadaPelaAgua()) {
    mostrarMensagemTemporaria("Caixa vazia", 1500);  // proteção da bomba
    registrarEventoRele(RELE_IRRIGACAO, false, "bloqueio_agua");
    return;
  }
  if (releSelecionadoControle == RELE_ENTRADA_AGUA && novoEstado && entradaAguaBloqueada()) {
    mostrarMensagemTemporaria(isnan(aguaPercentual) ? "Caixa sem leitura" : "Caixa cheia", 1500);
    registrarEventoRele(RELE_ENTRADA_AGUA, false, "bloqueio_caixa");
    return;
  }
  pausarClimaDoRele(releSelecionadoControle, "manual");
  acionarRele(releSelecionadoControle, novoEstado);
  registrarEventoRele(releSelecionadoControle, novoEstado, "manual");
  salvarEstadoNaMemoria();

  oledVoltaDescansoEm = millis() + TEMPO_EXIBICAO_OLED_MS;
  ultimaInteracaoMenuEm = millis();
  atualizarOLED = true;
}

// Ciclo do override: Automático -> Ligada -> Desligada.
void alternarModoControleLuz() {
  switch (modoControleLuz) {
    case LUZ_AUTOMATICA:
      modoControleLuz = LUZ_MANUAL_LIGADA;
      break;
    case LUZ_MANUAL_LIGADA:
      modoControleLuz = LUZ_MANUAL_DESLIGADA;
      break;
    case LUZ_MANUAL_DESLIGADA:
    default:
      modoControleLuz = LUZ_AUTOMATICA;
      break;
  }

  overrideLuzAte = (modoControleLuz == LUZ_AUTOMATICA) ? 0 : (millis() + duracaoOverrideLuzMs());

  const char* origem = (modoControleLuz == LUZ_AUTOMATICA) ? "retomou_automatico" : "override_manual";
  registrarEventoRele(RELE_LUZ, modoControleLuz == LUZ_MANUAL_LIGADA, origem);

  oledVoltaDescansoEm = millis() + TEMPO_EXIBICAO_OLED_MS;
  ultimaInteracaoMenuEm = millis();
  atualizarOLED = true;
  salvarEstadoNaMemoria();
}

// Versão do dashboard: define o modo direto, sem mexer nos timers do menu OLED.
void definirModoControleLuzRemoto(ModoControleLuz novoModo) {
  if (novoModo == modoControleLuz) return; // nada mudou, evita gravar/piscar à toa

  modoControleLuz = novoModo;
  overrideLuzAte = (modoControleLuz == LUZ_AUTOMATICA) ? 0 : (millis() + duracaoOverrideLuzMs());

  const char* origem = (modoControleLuz == LUZ_AUTOMATICA) ? "retomou_automatico" : "override_manual";
  registrarEventoRele(RELE_LUZ, modoControleLuz == LUZ_MANUAL_LIGADA, origem);

  atualizarOLED = true;
  salvarEstadoNaMemoria();
}

// Nomes exibidos no OLED e enviados à Hostinger (o dashboard usa os mesmos).
const char* nomeReleControle(int indiceRele) {
  switch (indiceRele) {
    case 0:
      return "Luz";
    case 1:
      return "Irrigacao";
    case 2:
      return "Ventilador";
    case 3:
      return "Umidificador";
    case 4:
      return "Circulacao de Ar";
    case 5:
      return "Aquecedor";
    case 6:
      return "Trava Acesso";
    case 7:
      return "Entrada de Agua";
    default:
      return "Rele";
  }
}

// Alterna entre vegetação e floração (muda a janela de luz).
void alternarModoCultivo() {
  if (modoAtual == VEGETACAO) {
    modoAtual = FLORACAO;
    mostrarMensagemTemporaria("Modo: Floracao", 1500);
    registrarEventoModo("floracao", "manual");
    registrarEventoFotoperiodo(FLORACAO, "manual");
  } else {
    modoAtual = VEGETACAO;
    mostrarMensagemTemporaria("Modo: Vegetativo", 1500);
    registrarEventoModo("vegetativo", "manual");
    registrarEventoFotoperiodo(VEGETACAO, "manual");
  }

  oledVoltaDescansoEm = millis() + TEMPO_EXIBICAO_OLED_MS;
  ultimaInteracaoMenuEm = millis();
  atualizarOLED = true;
  salvarEstadoNaMemoria();
}

// Versão do dashboard: define o modo direto.
void definirModoCultivoRemoto(ModoCultivo novoModo) {
  if (novoModo == modoAtual) return; // nada mudou, evita gravar/piscar à toa

  modoAtual = novoModo;
  mostrarMensagemTemporaria(modoAtual == FLORACAO ? "Modo: Floracao" : "Modo: Vegetativo", 1500);
  registrarEventoModo(modoAtual == FLORACAO ? "floracao" : "vegetativo", "web");
  registrarEventoFotoperiodo(modoAtual, "web"); // confirma ao painel o timer em uso na nova fase
  atualizarOLED = true;
  salvarEstadoNaMemoria();
}

// Pulso na trava; atualizarAcesso() fecha quando expira.
void liberarAcessoPor(unsigned long duracaoMs) {
  acionarRele(RELE_ACESSO, true);
  acessoAtivo = true;
  acessoDesligaEm = millis() + duracaoMs;
  atualizarOLED = true;
}

void liberarAcessoRemoto() {
  liberarAcessoPor(3000);
  beep(150);
  mostrarMensagemTemporaria("Porta Liberada", 1500);
  registrarEventoAcesso("web", "liberado");
}

void atualizarAcesso() {
  if (acessoAtivo && prazoVencido(acessoDesligaEm)) {
    acionarRele(RELE_ACESSO, false);
    acessoAtivo = false;
    atualizarOLED = true;
  }
}

// ---------------- PERSISTÊNCIA (NVRAM DO RTC DS1307) ----------------
// [0] marcador  [1] bitmask relés manuais  [2] modo  [3] override luz
// [4..7] expiração do override em unixtime (millis() zera no boot).
// Marcador 0xA6: umidificador no relé 3 e irrigação no relé 1 (firmware 2.6.3).
// Marcador 0xA5: layout antigo (umidificador no 1, irrigação no 3) -> convertido ao ler.
const uint8_t NVRAM_MARCADOR_VALIDO = 0xA6;
const uint8_t NVRAM_MARCADOR_ANTIGO = 0xA5;
const uint8_t NVRAM_ENDERECO_BASE = 0;
const uint8_t NVRAM_TAMANHO = 8;

const uint8_t NVRAM_MODO_LUZ_AUTO = 0;
const uint8_t NVRAM_MODO_LUZ_LIGADA = 1;
const uint8_t NVRAM_MODO_LUZ_DESLIGADA = 2;

// ---------------- PERSISTÊNCIA EM DOIS LUGARES ----------------
// A memória do DS1307 só se mantém com a bateria do módulo: sem ela, uma falta de energia
// apagava relés, fase e horários de luz. Por isso cada bloco vai também para a flash do ESP32
// (NVS "estado"), que não depende de bateria. A flash só é gravada quando o conteúdo muda.
void gravarBlocoEstado(const char* chave, uint8_t endereco, const uint8_t* buffer, size_t tamanho) {
  if (rtcDisponivel) rtc.writenvram(endereco, (uint8_t*)buffer, tamanho);
  Preferences p;
  if (!p.begin("estado", false)) return;
  uint8_t atual[16];
  bool igual = tamanho <= sizeof(atual) && p.getBytesLength(chave) == tamanho &&
               p.getBytes(chave, atual, tamanho) == tamanho && memcmp(atual, buffer, tamanho) == 0;
  if (!igual) p.putBytes(chave, buffer, tamanho);
  p.end();
}

// Lê da flash; se ainda não houver cópia (primeiro boot depois de atualizar), da memória do RTC.
bool lerBlocoEstado(const char* chave, uint8_t endereco, uint8_t* buffer, size_t tamanho, const char*& origem) {
  Preferences p;
  if (p.begin("estado", true)) {
    bool ok = p.getBytesLength(chave) == tamanho && p.getBytes(chave, buffer, tamanho) == tamanho;
    p.end();
    if (ok) {
      origem = "flash";
      return true;
    }
  }
  if (!rtcDisponivel) return false;
  rtc.readnvram(buffer, tamanho, endereco);
  origem = "RTC";
  return true;
}

// Último estado da luz (para o boot não apagar a luz enquanto a hora não é conhecida).
bool lerLuzSalva() {
  Preferences p;
  if (!p.begin("estado", true)) return false;
  bool ligada = p.getUChar("luz", 0) == 1;
  p.end();
  return ligada;
}

void salvarLuz(bool ligada) {
  Preferences p;
  if (!p.begin("estado", false)) return;
  if (p.getUChar("luz", 255) != (ligada ? 1 : 0)) p.putUChar("luz", ligada ? 1 : 0);
  p.end();
}

// Hora em que dá para confiar: NTP ou RTC que não parou.
bool horaConfiavel() {
  return horaSincronizada || (rtcDisponivel && !rtcPerdeuHora);
}

void salvarEstadoNaMemoria() {

  uint8_t bitmaskReles = 0;
  for (int i = 0; i < TOTAL_RELES; i++) {
    // Luz e trava não são restauradas.
    if (i == RELE_LUZ || i == RELE_ACESSO) continue;
    if (estadoReles[i]) {
      bitmaskReles |= (1 << i);
    }
  }

  uint8_t modoLuzByte = NVRAM_MODO_LUZ_AUTO;
  uint32_t expiraUnix = 0;
  if (modoControleLuz != LUZ_AUTOMATICA) {
    modoLuzByte = (modoControleLuz == LUZ_MANUAL_LIGADA) ? NVRAM_MODO_LUZ_LIGADA : NVRAM_MODO_LUZ_DESLIGADA;
    unsigned long restanteMs = msAtePrazo(overrideLuzAte);
    expiraUnix = obterAgora().unixtime() + (restanteMs / 1000UL);
  }

  uint8_t buffer[NVRAM_TAMANHO];
  buffer[0] = NVRAM_MARCADOR_VALIDO;
  buffer[1] = bitmaskReles;
  buffer[2] = (modoAtual == FLORACAO) ? 1 : 0;
  buffer[3] = modoLuzByte;
  buffer[4] = (uint8_t)(expiraUnix >> 24);
  buffer[5] = (uint8_t)(expiraUnix >> 16);
  buffer[6] = (uint8_t)(expiraUnix >> 8);
  buffer[7] = (uint8_t)(expiraUnix);

  gravarBlocoEstado("reles", NVRAM_ENDERECO_BASE, buffer, NVRAM_TAMANHO);
}

void restaurarEstadoDaMemoria() {
  uint8_t buffer[NVRAM_TAMANHO];
  const char* origem = "";
  if (!lerBlocoEstado("reles", NVRAM_ENDERECO_BASE, buffer, NVRAM_TAMANHO, origem)) {
    Serial.println("Sem estado salvo (nem flash nem RTC) - mantendo padroes de fabrica");
    return;
  }

  Serial.printf("Estado lido da %s - ", origem);
  Serial.print("marcador=0x");
  Serial.print(buffer[0], HEX);
  Serial.print(" bitmask=0x");
  Serial.print(buffer[1], HEX);
  Serial.print(" modoCultivo=");
  Serial.print(buffer[2]);
  Serial.print(" modoLuz=");
  Serial.print(buffer[3]);
  Serial.print(" expiraUnix=");
  Serial.println(((uint32_t)buffer[4] << 24) | ((uint32_t)buffer[5] << 16) |
                  ((uint32_t)buffer[6] << 8) | (uint32_t)buffer[7]);

  uint8_t bitmaskReles = buffer[1];
  if (buffer[0] == NVRAM_MARCADOR_ANTIGO) {
    // Layout antigo: troca os bits 1 e 3 para o umidificador não voltar como irrigação (e vice-versa).
    bool bit1 = bitmaskReles & (1 << 1);
    bool bit3 = bitmaskReles & (1 << 3);
    bitmaskReles &= ~((1 << 1) | (1 << 3));
    if (bit1) bitmaskReles |= (1 << 3);
    if (bit3) bitmaskReles |= (1 << 1);
    Serial.println("NVRAM no layout antigo - reles 1 e 3 convertidos (umidificador agora no rele 3)");
  } else if (buffer[0] != NVRAM_MARCADOR_VALIDO) {
    Serial.println("NVRAM sem marcador valido - mantendo padroes de fabrica "
                   "(memoria do RTC zerada? confira a bateria do modulo do relogio)");
    return;
  }

  modoAtual = (buffer[2] == 1) ? FLORACAO : VEGETACAO;

  // Restaura só os relés manuais; a trava nunca volta ligada.
  // A entrada de água também começa fechada: quem abre é a automação da caixa, com o sensor
  // já lendo (e o bit 7 de memórias antigas era a Saída de Ar, que não pode virar água ligada).
  for (int i = 0; i < TOTAL_RELES_MANUAIS; i++) {
    int idx = RELES_MANUAIS[i];
    bool ligado = idx != RELE_ENTRADA_AGUA && (bitmaskReles & (1 << idx));
    acionarRele(idx, ligado);
  }

  // Restaura o override se ainda não expirou; valida o byte contra lixo antigo.
  uint8_t modoLuzByte = buffer[3];
  bool modoLuzValido = (modoLuzByte == NVRAM_MODO_LUZ_AUTO ||
                         modoLuzByte == NVRAM_MODO_LUZ_LIGADA ||
                         modoLuzByte == NVRAM_MODO_LUZ_DESLIGADA);

  if (!modoLuzValido) {
    Serial.println("Byte de modoLuz invalido na NVRAM (dado antigo/residual) - mantendo automatico");
  } else if (modoLuzByte != NVRAM_MODO_LUZ_AUTO) {
    uint32_t expiraUnix = ((uint32_t)buffer[4] << 24) | ((uint32_t)buffer[5] << 16) |
                           ((uint32_t)buffer[6] << 8) | (uint32_t)buffer[7];
    uint32_t agoraUnix = obterAgora().unixtime();

    if (expiraUnix > agoraUnix) {
      // Limita ao maior tempo possível do modo manual: se o RTC perdeu a hora (sem bateria),
      // "agora" é a hora da compilação e a diferença pode passar de dias.
      uint32_t restanteSeg = min(expiraUnix - agoraUnix, (uint32_t)(DURACAO_LUZ_MANUAL_MAX_MIN * 60UL));
      modoControleLuz = (modoLuzByte == NVRAM_MODO_LUZ_LIGADA) ? LUZ_MANUAL_LIGADA : LUZ_MANUAL_DESLIGADA;
      overrideLuzAte = millis() + restanteSeg * 1000UL;
      Serial.println("Override manual da luz restaurado da NVRAM (ainda nao expirou)");
    } else {
      Serial.println("Override manual da luz tinha expirado durante o desligamento - mantendo automatico");
    }
  }

  Serial.println("Estado dos reles e modo de cultivo restaurados");
  atualizarOLED = true;
}

// Ao ligar, informa ao painel o estado real de cada relé manual (restaurado da memória do RTC
// ou desligado, se não havia memória). Sem isso, depois de um reinício ou de uma queda de energia
// o relé voltava ligado (ou desligado) e o servidor continuava com o estado antigo.
void registrarEstadoInicialReles() {
  for (int i = 0; i < TOTAL_RELES_MANUAIS; i++) {
    int idx = RELES_MANUAIS[i];
    registrarEventoRele(idx, estadoReles[idx], "boot");
  }
}

// Fotoperíodo: bloco próprio com marcador (versões antigas caem no padrão).
//   [8] 0x5B  [9..10] início veg (min)  [11..12] início flora (min)
const uint8_t NVRAM_FOTO_ENDERECO = 8;
const uint8_t NVRAM_FOTO_TAMANHO = 5;
const uint8_t NVRAM_FOTO_MARCADOR = 0x5B;

bool inicioLuzValido(int minutos) {
  return minutos >= 0 && minutos < 24 * 60;
}

void salvarFotoperiodoNaMemoria() {
  uint8_t buffer[NVRAM_FOTO_TAMANHO];
  buffer[0] = NVRAM_FOTO_MARCADOR;
  buffer[1] = (uint8_t)(inicioLuzVegetacaoMin >> 8);
  buffer[2] = (uint8_t)(inicioLuzVegetacaoMin & 0xFF);
  buffer[3] = (uint8_t)(inicioLuzFloracaoMin >> 8);
  buffer[4] = (uint8_t)(inicioLuzFloracaoMin & 0xFF);
  gravarBlocoEstado("foto", NVRAM_FOTO_ENDERECO, buffer, NVRAM_FOTO_TAMANHO);
}

void restaurarFotoperiodoDaMemoria() {
  uint8_t buffer[NVRAM_FOTO_TAMANHO];
  const char* origem = "";
  if (!lerBlocoEstado("foto", NVRAM_FOTO_ENDERECO, buffer, NVRAM_FOTO_TAMANHO, origem) ||
      buffer[0] != NVRAM_FOTO_MARCADOR) {
    Serial.println("NVRAM sem fotoperiodo salvo - usando horarios padrao (16h veg / 19h flora)");
    return;
  }
  int veg = ((int)buffer[1] << 8) | buffer[2];
  int flora = ((int)buffer[3] << 8) | buffer[4];
  if (inicioLuzValido(veg)) inicioLuzVegetacaoMin = veg;
  if (inicioLuzValido(flora)) inicioLuzFloracaoMin = flora;
  Serial.printf("Fotoperiodo restaurado da %s: veg inicia %02d:%02d, flora inicia %02d:%02d\n", origem,
                inicioLuzVegetacaoMin / 60, inicioLuzVegetacaoMin % 60,
                inicioLuzFloracaoMin / 60, inicioLuzFloracaoMin % 60);
}

// Duração do modo manual da luz: [13] 0x6C  [14] minutos.
const uint8_t NVRAM_LUZ_ENDERECO = 13;
const uint8_t NVRAM_LUZ_MARCADOR = 0x6C;

bool duracaoLuzValida(int minutos) {
  // Opções do painel: 15, 30, 60 ou DURACAO_LUZ_MANUAL_MAX_MIN (120).
  return minutos == 15 || minutos == 30 || minutos == 60 || minutos == 120;
}

void salvarDuracaoLuzNaMemoria() {
  uint8_t buffer[2] = { NVRAM_LUZ_MARCADOR, (uint8_t)duracaoOverrideLuzMin };
  gravarBlocoEstado("luzdur", NVRAM_LUZ_ENDERECO, buffer, 2);
}

void restaurarDuracaoLuzDaMemoria() {
  uint8_t buffer[2];
  const char* origem = "";
  if (lerBlocoEstado("luzdur", NVRAM_LUZ_ENDERECO, buffer, 2, origem) &&
      buffer[0] == NVRAM_LUZ_MARCADOR && duracaoLuzValida(buffer[1])) {
    duracaoOverrideLuzMin = buffer[1];
  }
  Serial.printf("Modo manual da luz: %d min\n", duracaoOverrideLuzMin);
}

// Confirma ao painel a duração em uso (ao ligar e após cada comando).
void registrarEventoDuracaoLuz(const char* origem) {
  enfileirarComandoHostinger("luz_duracao", "Luz", String(duracaoOverrideLuzMin), origem);
}

void definirDuracaoLuzRemoto(int minutos) {
  if (!duracaoLuzValida(minutos)) {
    Serial.printf("Hostinger: duracao do modo manual invalida: %d\n", minutos);
    return;
  }
  if (minutos != duracaoOverrideLuzMin) {
    duracaoOverrideLuzMin = minutos;
    salvarDuracaoLuzNaMemoria();
    // Um manual já ativo passa a valer pela nova duração, contada a partir de agora.
    if (modoControleLuz != LUZ_AUTOMATICA) overrideLuzAte = millis() + duracaoOverrideLuzMs();
  }
  registrarEventoDuracaoLuz("web");
}

// ---------------- CLIMA POR VPD (só o umidificador) ----------------
// Roda no próprio ESP32 (funciona sem internet). O usuário escolhe a fase do clima
// (muda, vegetação ou floração) e a faixa de VPD dela. Só o umidificador age, usando a faixa inteira:
//   o VPD deve ficar SEMPRE dentro da faixa, então o umidificador age antes das bordas:
//   liga no "ponto de ligar" (25% da largura abaixo do máximo; faixa 1,20–1,60 -> 1,50),
//   umidifica até o "ponto de desligar" (25% acima do mínimo -> 1,30) e desliga;
//   fica desligado até o VPD voltar ao ponto de ligar.
//   A 10% de cada borda (1,56 / 1,24) age na hora, sem confirmação nem tempo mínimo:
//   perto do máximo liga imediatamente (prioridade); perto do mínimo só espera 1 min desde a última troca.
// O aquecedor NÃO participa deste controle (tem a automação própria "aquecedor noturno", mais abaixo).
// Trava: o umidificador nunca passa de travaUmid % (travaTemp segue no comando só por compatibilidade).
//
// Contra o liga/desliga curto (névoa do umidificador batendo no sensor, estufa pequena):
//   - o controle usa a média dos últimos 60 s (12 amostras a cada 5 s) descartando os 2 valores
//     mais altos e os 2 mais baixos, então picos curtos de névoa no sensor não contam;
//   - a condição precisa se manter por 30 s seguidos antes de ligar ou desligar;
//   - o umidificador fica no mínimo minLigado minutos ligado e minDesligado minutos desligado.
//   A trava e a falta de sensor desligam na hora (segurança), sem esperar esses tempos.
// Cada ação manda ao painel um evento "clima_leitura" com a leitura e o motivo.
//
// Comando do painel: tipo "clima_vpd", alvo "clima",
//   valor "ativa;fase;min;max;travaTemp;travaUmid;minLigado;minDesligado"
//   ex.: "1;2;1.20;1.60;28.0;60;3;3" (fase: 0 muda, 1 vegetação, 2 floração, 3 germinação; tempos em minutos).
//   A trava de umidade vem no comando e muda com a fase (o painel guarda uma por fase: a germinação
//   precisa de ar bem úmido, ~90%, e a floração não).
//   O formato antigo, sem os dois tempos, também é aceito (usa 3 e 3 min).
// Um comando manual no umidificador (painel ou OLED) pausa o clima.
struct ClimaVpd {
  bool ativa;
  int fase;
  float min;
  float max;
  float travaTemp;
  float travaUmid;
  int minLigado;     // minutos
  int minDesligado;  // minutos
};
ClimaVpd clima = { false, 2, 1.20f, 1.60f, 28.0f, 60.0f, 3, 3 };
const char* NOMES_FASE_CLIMA[] = { "muda", "vegetacao", "floracao", "germinacao" };
const unsigned long INTERVALO_CLIMA_MS = 5000;     // amostra e avalia a cada 5 s
const int AMOSTRAS_MEDIA_CLIMA = 12;               // 12 x 5 s = média de 60 s
const int AMOSTRAS_MINIMAS_CLIMA = 6;              // precisa de 30 s de leitura para agir
const unsigned long CONFIRMACAO_CLIMA_MS = 30000;  // condição sustentada por 30 s
const float FOLGA_TRAVA_UMID = 2.0f;  // só volta a ligar o umidificador 2% abaixo da trava
// O VPD deve ficar SEMPRE dentro da faixa. Por isso o umidificador age antes das bordas:
//   liga a 25% da largura abaixo do máximo e desliga a 25% acima do mínimo
//   (ex.: faixa 1,20–1,60 → liga em 1,50 e desliga em 1,30);
//   a 10% de cada borda (1,56 / 1,24) age na hora, sem confirmação nem tempo mínimo.
const float MARGEM_ACAO_FRACAO = 0.25f;
const float MARGEM_URGENTE_FRACAO = 0.10f;
const unsigned long INTERVALO_MINIMO_PISO_MS = 60000;  // perto do mínimo: ainda espera 1 min desde a última troca
unsigned long ultimaAvaliacaoClimaEm = 0;

float amostrasTempClima[AMOSTRAS_MEDIA_CLIMA];
float amostrasUmidClima[AMOSTRAS_MEDIA_CLIMA];
int proximaAmostraClima = 0;
bool amostrasClimaIniciadas = false;

// Estado de controle de cada relé do clima.
struct ControleClima {
  int rele;
  unsigned long mudouEm;      // quando o relé mudou de estado (0 = desconhecido, ex.: depois de ligar o ESP32)
  bool ultimoEstado;
  bool pedido;                // estado pedido aguardando confirmação
  unsigned long pedidoDesde;  // 0 = nenhum pedido
};
ControleClima ctlUmidificador = { RELE_UMIDIFICADOR, 0, false, false, 0 };

String valorClima(const ClimaVpd& c) {
  return String(c.ativa ? 1 : 0) + ";" + String(c.fase) + ";" + String(c.min, 2) + ";" + String(c.max, 2) + ";" +
         String(c.travaTemp, 1) + ";" + String((int)roundf(c.travaUmid)) + ";" + String(c.minLigado) + ";" + String(c.minDesligado);
}

void registrarEventoClima(const char* origem) {
  enfileirarComandoHostinger("clima_vpd", "clima", valorClima(clima), origem);
}

void salvarClima() {
  Preferences p;
  p.begin("clima", false);
  p.putString("cfg", valorClima(clima));
  p.end();
}

// Lê "ativa;fase;min;max;travaTemp;travaUmid[;minLigado;minDesligado]"; false se inválido.
bool interpretarValorClima(const String& valor, ClimaVpd& saida) {
  int at = -1, fase = -1, mLig = 3, mDes = 3;
  float mn = NAN, mx = NAN, tt = NAN, tu = NAN;
  int lidos = sscanf(valor.c_str(), "%d;%d;%f;%f;%f;%f;%d;%d", &at, &fase, &mn, &mx, &tt, &tu, &mLig, &mDes);
  if (lidos != 6 && lidos != 8) return false;
  if ((at != 0 && at != 1) || fase < 0 || fase > 3) return false;
  if (isnan(mn) || isnan(mx) || mn < 0.2f || mx > 2.5f || mx - mn < 0.1f) return false;
  if (isnan(tt) || tt < 15.0f || tt > 40.0f || isnan(tu) || tu < 30.0f || tu > 95.0f) return false;
  if (mLig < 1 || mLig > 15 || mDes < 1 || mDes > 15) return false;
  saida = { at == 1, fase, mn, mx, tt, tu, mLig, mDes };
  return true;
}

void restaurarClima() {
  Preferences p;
  p.begin("clima", true);
  String salvo = p.getString("cfg", "");
  p.end();
  ClimaVpd lido;
  if (salvo.length() > 0 && interpretarValorClima(salvo, lido)) clima = lido;

  // Uma vez só, ao atualizar para o 2.7.2: o aquecedor deixou de ser controlado pelo clima.
  // Se ele estava ligado pela versão anterior, desliga para não ficar ligado indefinidamente.
  Preferences pm;
  pm.begin("clima", false);
  if (!pm.getBool("aq_fora", false)) {
    if (estadoReles[RELE_AQUECEDOR]) {
      acionarRele(RELE_AQUECEDOR, false);
      salvarEstadoNaMemoria();
      Serial.println("Clima por VPD sem aquecedor: aquecedor desligado uma vez na atualizacao");
    }
    pm.putBool("aq_fora", true);
  }
  pm.end();
  Serial.printf("Clima por VPD: %s, fase %s, %.2f-%.2f kPa, travas %.1f C / %.0f%%, minimo %d/%d min\n",
                clima.ativa ? "ativo" : "desativado", NOMES_FASE_CLIMA[clima.fase], clima.min, clima.max,
                clima.travaTemp, clima.travaUmid, clima.minLigado, clima.minDesligado);
}

void definirClimaRemoto(const String& valor) {
  ClimaVpd novo;
  if (!interpretarValorClima(valor, novo)) {
    Serial.println("Hostinger: clima_vpd invalido: " + valor);
    return;
  }
  clima = novo;
  ctlUmidificador.pedidoDesde = 0;   // pedido pendente recomeça com a configuração nova
  ultimaAvaliacaoClimaEm = 0;
  salvarClima();
  registrarEventoClima("web");
  // Ao desativar, os relés ficam como estão; o usuário decide pelos interruptores.
  atualizarOLED = true;
}

// Comando manual no umidificador: o clima pausa (o comando manual vale).
// Comando manual no aquecedor: o aquecedor noturno pausa.
void pausarAquecedorNoturno(const char* origem);
void pausarCaixaAuto(const char* origem);
void pausarClimaDoRele(int indiceRele, const char* origem) {
  if (indiceRele == RELE_AQUECEDOR) { pausarAquecedorNoturno(origem); return; }
  if (indiceRele == RELE_ENTRADA_AGUA) { pausarCaixaAuto(strcmp(origem, "manual") == 0 ? "pausa_oled" : "pausa_painel"); return; }
  if (!clima.ativa || indiceRele != RELE_UMIDIFICADOR) return;
  clima.ativa = false;
  salvarClima();
  // "pausa_*" diferencia a pausa por comando manual da desativação pelo painel.
  registrarEventoClima(strcmp(origem, "manual") == 0 ? "pausa_oled" : "pausa_painel");
  Serial.println("Clima por VPD pausado por comando manual");
}

// Média sem os extremos: ordena e descarta os 2 maiores e os 2 menores (com 8 ou mais amostras).
float mediaSemExtremos(float* valores, int n) {
  for (int i = 1; i < n; i++) {  // ordenação por inserção (n <= 12)
    float v = valores[i];
    int j = i - 1;
    while (j >= 0 && valores[j] > v) { valores[j + 1] = valores[j]; j--; }
    valores[j + 1] = v;
  }
  int corte = n >= 8 ? 2 : 0;
  float soma = 0;
  for (int i = corte; i < n - corte; i++) soma += valores[i];
  return soma / (n - 2 * corte);
}

// Guarda a leitura instantânea e devolve a média dos últimos 60 s sem os extremos.
void amostrarClima(float& tempMedia, float& umidMedia, int& validas) {
  if (!amostrasClimaIniciadas) {
    for (int i = 0; i < AMOSTRAS_MEDIA_CLIMA; i++) { amostrasTempClima[i] = NAN; amostrasUmidClima[i] = NAN; }
    amostrasClimaIniciadas = true;
  }
  amostrasTempClima[proximaAmostraClima] = tempAtual;
  amostrasUmidClima[proximaAmostraClima] = umidAtual;
  proximaAmostraClima = (proximaAmostraClima + 1) % AMOSTRAS_MEDIA_CLIMA;
  float t[AMOSTRAS_MEDIA_CLIMA], u[AMOSTRAS_MEDIA_CLIMA];
  validas = 0;
  for (int i = 0; i < AMOSTRAS_MEDIA_CLIMA; i++) {
    if (isnan(amostrasTempClima[i]) || isnan(amostrasUmidClima[i])) continue;
    t[validas] = amostrasTempClima[i];
    u[validas] = amostrasUmidClima[i];
    validas++;
  }
  tempMedia = validas > 0 ? mediaSemExtremos(t, validas) : NAN;
  umidMedia = validas > 0 ? mediaSemExtremos(u, validas) : NAN;
}

// Liga/desliga o relé e avisa o painel com a leitura (média) e o motivo da ação.
void executarAcaoClima(ControleClima& ctl, bool ligar, const char* motivo, float vpd, float temp, float umid) {
  String leitura = String(ligar ? 1 : 0) + ";" + (isnan(vpd) ? String("") : String(vpd, 2)) + ";" +
                   (isnan(temp) ? String("") : String(temp, 1)) + ";" + (isnan(umid) ? String("") : String(umid, 0)) + ";" + motivo;
  enfileirarComandoHostinger("clima_leitura", nomeReleControle(ctl.rele), leitura, "automacao");
  acionarRele(ctl.rele, ligar);
  registrarEventoRele(ctl.rele, ligar, "automacao");
  salvarEstadoNaMemoria();
  ctl.mudouEm = millis();
  ctl.ultimoEstado = ligar;
  ctl.pedidoDesde = 0;
  atualizarOLED = true;
}

// Decide se o pedido vira ação: segurança age na hora; o resto precisa de confirmação e do tempo mínimo.
// urgente: o VPD está quase saindo da faixa; age sem esperar a confirmação nem o tempo mínimo.
void decidirClima(ControleClima& ctl, bool desejado, bool seguranca, const char* motivo, float vpd, float temp, float umid, bool urgente = false) {
  bool atual = estadoReles[ctl.rele];
  if (desejado == atual) { ctl.pedidoDesde = 0; return; }
  if (seguranca && !desejado) { executarAcaoClima(ctl, false, motivo, vpd, temp, umid); return; }
  if (urgente) {
    // Perto do máximo liga na hora (prioridade: nunca passar do máximo).
    // Perto do mínimo espera 1 min desde a última troca, para não picotar o aparelho.
    if (desejado || ctl.mudouEm == 0 || millis() - ctl.mudouEm >= INTERVALO_MINIMO_PISO_MS) executarAcaoClima(ctl, desejado, motivo, vpd, temp, umid);
    return;
  }

  if (ctl.pedidoDesde == 0 || ctl.pedido != desejado) {  // novo pedido: começa a confirmar
    ctl.pedido = desejado;
    ctl.pedidoDesde = millis();
    return;
  }
  if (millis() - ctl.pedidoDesde < CONFIRMACAO_CLIMA_MS) return;

  unsigned long minimo = (unsigned long)(atual ? clima.minLigado : clima.minDesligado) * 60000UL;
  if (ctl.mudouEm != 0 && millis() - ctl.mudouEm < minimo) return;  // ainda dentro do tempo mínimo

  executarAcaoClima(ctl, desejado, motivo, vpd, temp, umid);
}

// Mudança feita fora do clima (comando manual, restauração ao ligar): reinicia o tempo mínimo a partir dela.
void acompanharMudancaExterna(ControleClima& ctl) {
  bool estado = estadoReles[ctl.rele];
  if (estado != ctl.ultimoEstado) {
    ctl.ultimoEstado = estado;
    ctl.mudouEm = millis();
    ctl.pedidoDesde = 0;
  }
}

// ---------------- AQUECEDOR NOTURNO ----------------
// Roda no próprio ESP32 (funciona sem internet). Vale só com a luz apagada PELO TIMER
// (um desligamento manual da luz durante o dia não conta como noite):
//   - quando a luz apaga, liga o aquecedor;
//   - desliga quando o VPD (média de 60 s) chega no ponto de desligar da fase do clima;
//   - volta a ligar se o VPD ficar abaixo do ponto de ligar por 5 min seguidos, e desliga
//     de novo no mesmo ponto de desligar;
//     Pontos (sempre relativos à faixa da fase): liga abaixo do mínimo, desliga em máximo - 0,20.
//       muda       0,40-0,80: liga abaixo de 0,40   desliga em 0,60
//       vegetação  0,80-1,20: liga abaixo de 0,80   desliga em 1,00
//       floração   1,20-1,60: liga abaixo de 1,20   desliga em 1,40
//   - quando a luz acende, desliga.
// Segurança (age na hora): sem leitura do sensor, ou temperatura na trava (travaTemp do clima).
// Depois da trava só volta a ligar 1 °C abaixo dela.
// Usa a faixa e a travaTemp do comando "clima_vpd", mesmo com o clima do umidificador desativado.
// Comando do painel: tipo "aquecedor_noturno", alvo "aquecedor", valor "1" ou "0".
// Um comando manual no aquecedor (painel ou OLED) pausa a automação.
// Cada ação manda "clima_leitura" (alvo Aquecedor) com a leitura e o motivo:
//   luz_apagou, alvo_noturno, abaixo_min, luz_acendeu, trava_temp, sem_sensor.
bool aqNoturnoAtivo = false;
const float AQ_NOTURNO_MARGEM_KPA = 0.20f;                      // desliga em máximo - 0,20
const unsigned long AQ_NOTURNO_ABAIXO_MS = 5UL * 60UL * 1000UL; // abaixo do ponto de ligar por 5 min -> religa
const float AQ_NOTURNO_FOLGA_TRAVA_C = 1.0f;                    // só religa 1 °C abaixo da trava
bool aqNoiteConhecida = false;    // já viu o estado da luz pelo menos uma vez desde que foi ativado
bool aqNoiteAnterior = false;
bool aqLigarAoAnoitecer = false;  // a luz acabou de apagar (ou a automação foi ativada à noite)
unsigned long aqAbaixoDesde = 0;  // desde quando o VPD está abaixo do ponto de ligar (0 = não está)

void registrarEventoAquecedorNoturno(const char* origem) {
  enfileirarComandoHostinger("aquecedor_noturno", "aquecedor", aqNoturnoAtivo ? "1" : "0", origem);
}

void salvarAquecedorNoturno() {
  Preferences p;
  p.begin("clima", false);
  p.putBool("aq_not", aqNoturnoAtivo);
  p.end();
}

void restaurarAquecedorNoturno() {
  Preferences p;
  p.begin("clima", true);
  aqNoturnoAtivo = p.getBool("aq_not", false);
  p.end();
  Serial.printf("Aquecedor noturno: %s\n", aqNoturnoAtivo ? "ativo" : "desativado");
}

void reiniciarAquecedorNoturno() {
  aqNoiteConhecida = false;
  aqLigarAoAnoitecer = false;
  aqAbaixoDesde = 0;
}

void definirAquecedorNoturnoRemoto(const String& valor) {
  if (valor != "1" && valor != "0") {
    Serial.println("Hostinger: aquecedor_noturno invalido: " + valor);
    return;
  }
  bool novo = valor == "1";
  bool mudou = novo != aqNoturnoAtivo;
  aqNoturnoAtivo = novo;
  if (mudou) {
    reiniciarAquecedorNoturno();
    aqLigarAoAnoitecer = novo;  // ativado durante a noite: já começa aquecendo, como se a luz tivesse apagado agora
    salvarAquecedorNoturno();
  }
  registrarEventoAquecedorNoturno("web");
  // Ao desativar pelo painel, o aquecedor desliga: sem a automação não há mais trava de temperatura
  // cuidando dele. (Antes ficava como estava, podendo seguir ligado sem nenhuma proteção.)
  // Para usar o aquecedor no manual, ligue pelo interruptor depois de desativar.
  if (mudou && !novo && estadoReles[RELE_AQUECEDOR]) {
    acionarRele(RELE_AQUECEDOR, false);
    registrarEventoRele(RELE_AQUECEDOR, false, "web");
    salvarEstadoNaMemoria();
    Serial.println("Aquecedor noturno desativado: aquecedor desligado");
  }
  atualizarOLED = true;
}

void pausarAquecedorNoturno(const char* origem) {
  if (!aqNoturnoAtivo) return;
  aqNoturnoAtivo = false;
  reiniciarAquecedorNoturno();
  salvarAquecedorNoturno();
  registrarEventoAquecedorNoturno(strcmp(origem, "manual") == 0 ? "pausa_oled" : "pausa_painel");
  Serial.println("Aquecedor noturno pausado por comando manual");
}

// =========================================================================
//        ENCHIMENTO AUTOMÁTICO DA CAIXA D'ÁGUA (relé 7 "Entrada de Agua")
// =========================================================================
// Abre a entrada de água quando a caixa chega no MÍNIMO e fecha no MÁXIMO (% da capacidade de 70 L).
// Comando do painel: tipo "caixa_auto", alvo "caixa", valor "ativa;min;max" (ex.: "1;30;90").
// Limites (iguais aos do servidor, caixa_auto_valido()): mínimo 5-85 %, máximo 20-95 %,
// máximo pelo menos 10 pontos acima do mínimo. O máximo para em 95 %: acima disso a água entra
// na zona cega do sensor e a leitura some.
// Segurança (vale também com a entrada aberta à mão):
//   - nunca enche acima do máximo;
//   - sem leitura do sensor, fecha na hora (não saberia quando parar) e não abre;
//   - aberta há 10 min sem a caixa subir 2 L (falta d'água, registro fechado, mangueira solta): fecha
//     e PAUSA a automação, para não ficar tentando; reative pelo painel depois de conferir;
//   - aberta por 60 min seguidos: fecha e pausa a automação.
// Um comando manual na entrada de água (painel ou OLED) pausa a automação, como no clima.
// Cada ação registra o relé com a origem: caixa_min, caixa_max, caixa_sem_leitura, caixa_sem_vazao, caixa_tempo.
// Pausas registram "caixa_auto" com a origem: pausa_painel, pausa_oled, trava_vazao, trava_tempo.
struct CaixaAuto {
  bool ativa;
  int minPct;
  int maxPct;
};
const CaixaAuto CAIXA_AUTO_PADRAO = { true, 30, 90 };  // servidor: CAIXA_AUTO_PADRAO_FIRMWARE = "1;30;90"
CaixaAuto caixaAuto = CAIXA_AUTO_PADRAO;
const int CAIXA_AUTO_MIN_MENOR = 5, CAIXA_AUTO_MIN_MAIOR = 85;
const int CAIXA_AUTO_MAX_MENOR = 20, CAIXA_AUTO_MAX_MAIOR = 95;
const int CAIXA_AUTO_FAIXA_MINIMA = 10;
const unsigned long CAIXA_VAZAO_JANELA_MS = 10UL * 60UL * 1000UL; // a cada 10 min aberta...
const float CAIXA_VAZAO_MINIMA_L = 2.0f;                          // ...a caixa tem que ter subido 2 L
const unsigned long CAIXA_ABERTA_MAX_MS = 60UL * 60UL * 1000UL;   // aberta por no máximo 60 min seguidos
unsigned long caixaAbertaEm = 0;      // quando a entrada abriu (0 = fechada)
unsigned long caixaJanelaEm = 0;      // início da janela de vazão
float caixaLitrosJanela = NAN;        // litros no início da janela

String valorCaixaAuto() {
  return String(caixaAuto.ativa ? 1 : 0) + ";" + String(caixaAuto.minPct) + ";" + String(caixaAuto.maxPct);
}

void registrarEventoCaixaAuto(const char* origem) {
  enfileirarComandoHostinger("caixa_auto", "caixa", valorCaixaAuto(), origem);
}

bool interpretarCaixaAuto(const String& valor, CaixaAuto& saida) {
  int at = -1, mn = -1, mx = -1;
  char resto = 0;
  if (sscanf(valor.c_str(), "%d;%d;%d%c", &at, &mn, &mx, &resto) != 3) return false;
  if (at != 0 && at != 1) return false;
  if (mn < CAIXA_AUTO_MIN_MENOR || mn > CAIXA_AUTO_MIN_MAIOR) return false;
  if (mx < CAIXA_AUTO_MAX_MENOR || mx > CAIXA_AUTO_MAX_MAIOR) return false;
  if (mx - mn < CAIXA_AUTO_FAIXA_MINIMA) return false;
  saida = { at == 1, mn, mx };
  return true;
}

void salvarCaixaAuto() {
  Preferences p;
  p.begin("caixa", false);
  p.putBool("ativa", caixaAuto.ativa);
  p.putInt("min", caixaAuto.minPct);
  p.putInt("max", caixaAuto.maxPct);
  p.end();
}

void restaurarCaixaAuto() {
  Preferences p;
  p.begin("caixa", true);
  CaixaAuto lida = {
    p.getBool("ativa", CAIXA_AUTO_PADRAO.ativa),
    p.getInt("min", CAIXA_AUTO_PADRAO.minPct),
    p.getInt("max", CAIXA_AUTO_PADRAO.maxPct),
  };
  p.end();
  CaixaAuto conferida;
  String texto = String(lida.ativa ? 1 : 0) + ";" + String(lida.minPct) + ";" + String(lida.maxPct);
  caixaAuto = interpretarCaixaAuto(texto, conferida) ? conferida : CAIXA_AUTO_PADRAO;
  Serial.printf("Caixa d'agua - enchimento automatico %s (enche em %d%%, para em %d%%)\n",
                caixaAuto.ativa ? "ativo" : "desativado", caixaAuto.minPct, caixaAuto.maxPct);
}

// Por que a entrada de água não pode abrir agora ("" = pode).
const char* motivoBloqueioEntradaAgua() {
  if (isnan(aguaPercentual)) return "caixa sem leitura do sensor";
  if (aguaPercentual >= caixaAuto.maxPct) return "caixa no maximo";
  return "";
}

bool entradaAguaBloqueada() {
  return motivoBloqueioEntradaAgua()[0] != '\0';
}

void acionarEntradaAgua(bool abrir, const char* origem) {
  if (estadoReles[RELE_ENTRADA_AGUA] == abrir) return;
  acionarRele(RELE_ENTRADA_AGUA, abrir);
  if (abrir) {  // as contagens de vazão e de tempo começam agora
    caixaAbertaEm = caixaJanelaEm = millis();
    caixaLitrosJanela = aguaLitros;
  }
  registrarEventoRele(RELE_ENTRADA_AGUA, abrir, origem);
  salvarEstadoNaMemoria();
  atualizarOLED = true;
  Serial.printf("Caixa d'agua - entrada de agua %s (%s) | %.1f L (%.0f%%)\n",
                abrir ? "ABERTA" : "FECHADA", origem, aguaLitros, aguaPercentual);
}

// Pausa a automação (comando manual na entrada de água ou trava de segurança).
void pausarCaixaAuto(const char* origem) {
  if (!caixaAuto.ativa) return;
  caixaAuto.ativa = false;
  salvarCaixaAuto();
  registrarEventoCaixaAuto(origem);
  Serial.printf("Caixa d'agua - enchimento automatico pausado (%s)\n", origem);
}

void definirCaixaAutoRemoto(const String& valor) {
  CaixaAuto novo;
  if (!interpretarCaixaAuto(valor, novo)) {
    Serial.println("Hostinger: caixa_auto invalido: " + valor);
    return;
  }
  caixaAuto = novo;
  salvarCaixaAuto();
  registrarEventoCaixaAuto("web");
  // Desativada pelo painel com a entrada aberta pela automação: fecha (sem ela ninguém fecharia
  // no máximo). As travas de segurança continuam valendo para a entrada aberta à mão.
  if (!novo.ativa && estadoReles[RELE_ENTRADA_AGUA]) acionarEntradaAgua(false, "web");
  atualizarOLED = true;
}

// Chamada a cada volta do loop(); só age quando algo muda.
void atualizarEnchimentoCaixa() {
  unsigned long agora = millis();
  if (estadoReles[RELE_ENTRADA_AGUA]) {
    if (caixaAbertaEm == 0) {  // acabou de abrir (pela automação, pelo painel ou pelo OLED)
      caixaAbertaEm = caixaJanelaEm = agora;
      caixaLitrosJanela = aguaLitros;
    }
    if (isnan(aguaPercentual)) { acionarEntradaAgua(false, "caixa_sem_leitura"); return; }
    if (aguaPercentual >= caixaAuto.maxPct) { acionarEntradaAgua(false, "caixa_max"); return; }
    if (isnan(caixaLitrosJanela)) caixaLitrosJanela = aguaLitros;
    if (agora - caixaJanelaEm >= CAIXA_VAZAO_JANELA_MS) {
      if (aguaLitros - caixaLitrosJanela < CAIXA_VAZAO_MINIMA_L) {
        acionarEntradaAgua(false, "caixa_sem_vazao");
        pausarCaixaAuto("trava_vazao");
        return;
      }
      caixaJanelaEm = agora;
      caixaLitrosJanela = aguaLitros;
    }
    if (agora - caixaAbertaEm >= CAIXA_ABERTA_MAX_MS) {
      acionarEntradaAgua(false, "caixa_tempo");
      pausarCaixaAuto("trava_tempo");
    }
    return;
  }
  caixaAbertaEm = 0;
  if (!caixaAuto.ativa || isnan(aguaPercentual)) return;
  if (aguaPercentual <= caixaAuto.minPct) acionarEntradaAgua(true, "caixa_min");
}

void acaoAquecedorNoturno(bool ligar, const char* motivo, float vpd, float temp, float umid) {
  if (estadoReles[RELE_AQUECEDOR] == ligar) return;
  String leitura = String(ligar ? 1 : 0) + ";" + (isnan(vpd) ? String("") : String(vpd, 2)) + ";" +
                   (isnan(temp) ? String("") : String(temp, 1)) + ";" + (isnan(umid) ? String("") : String(umid, 0)) + ";" + motivo;
  enfileirarComandoHostinger("clima_leitura", nomeReleControle(RELE_AQUECEDOR), leitura, "automacao");
  acionarRele(RELE_AQUECEDOR, ligar);
  registrarEventoRele(RELE_AQUECEDOR, ligar, "automacao");
  salvarEstadoNaMemoria();
  aqAbaixoDesde = 0;
  atualizarOLED = true;
  Serial.printf("Aquecedor noturno: %s (%s)\n", ligar ? "ligou" : "desligou", motivo);
}

// Chamado a cada 5 s por atualizarClima(), com a média de 60 s já calculada.
void atualizarAquecedorNoturno(float temp, float umid, int validas) {
  if (!aqNoturnoAtivo) return;
  bool ligado = estadoReles[RELE_AQUECEDOR];

  // SEGURANÇA PRIMEIRO, antes de qualquer outra condição (inclusive a da hora): o aquecedor pode ter
  // voltado ligado da memória depois de um reinício, e sem a hora certa as travas abaixo não rodavam.
  // 1) Sem leitura do sensor: desliga na hora e não liga.
  if (isnan(tempAtual) || isnan(umidAtual) || validas == 0) {
    aqAbaixoDesde = 0;
    if (ligado) acaoAquecedorNoturno(false, "sem_sensor", NAN, NAN, NAN);
    return;
  }
  // 2) Trava de temperatura (média ou leitura instantânea): desliga na hora.
  if (temp >= clima.travaTemp || tempAtual >= clima.travaTemp) {
    aqLigarAoAnoitecer = false;
    aqAbaixoDesde = 0;
    if (ligado) acaoAquecedorNoturno(false, "trava_temp", calcularVPD(temp, umid), temp, umid);
    return;
  }

  if (!horaConfiavel()) return;  // sem a hora certa não dá para saber se é noite

  bool noite = !luzDeveEstarLigada(obterAgora());
  if (aqNoiteConhecida && noite && !aqNoiteAnterior) aqLigarAoAnoitecer = true;  // a luz acabou de apagar
  aqNoiteAnterior = noite;
  aqNoiteConhecida = true;

  // Dia: o aquecedor noturno não age; se ficou ligado, desliga.
  if (!noite) {
    aqLigarAoAnoitecer = false;
    aqAbaixoDesde = 0;
    if (ligado) acaoAquecedorNoturno(false, "luz_acendeu", NAN, temp, umid);
    return;
  }

  // (Falta de sensor e trava de temperatura já foram tratadas no início da função.)
  if (validas < AMOSTRAS_MINIMAS_CLIMA) return;  // média ainda se formando (primeiros 30 s)

  float vpd = calcularVPD(temp, umid);
  // Pontos da fase do clima: liga abaixo do mínimo da faixa e desliga em máximo - 0,20.
  float pontoLigar = clima.min;
  float alvo = clima.max - AQ_NOTURNO_MARGEM_KPA;
  if (alvo <= pontoLigar) alvo = (clima.min + clima.max) / 2.0f;  // faixa estreita demais para a margem

  if (ligado) {
    aqLigarAoAnoitecer = false;
    if (vpd >= alvo) acaoAquecedorNoturno(false, "alvo_noturno", vpd, temp, umid);
    return;
  }

  bool podeLigar = temp < clima.travaTemp - AQ_NOTURNO_FOLGA_TRAVA_C && tempAtual < clima.travaTemp - AQ_NOTURNO_FOLGA_TRAVA_C;

  // A luz apagou: liga (a não ser que o VPD já esteja no alvo).
  if (aqLigarAoAnoitecer) {
    aqLigarAoAnoitecer = false;
    if (vpd < alvo && podeLigar) { acaoAquecedorNoturno(true, "luz_apagou", vpd, temp, umid); return; }
  }

  // Desligado durante a noite: religa se o VPD ficar abaixo do ponto de ligar por 5 min seguidos.
  if (vpd < pontoLigar) {
    if (aqAbaixoDesde == 0) aqAbaixoDesde = millis() | 1UL;  // nunca 0, que significa "não está abaixo"
    else if (millis() - aqAbaixoDesde >= AQ_NOTURNO_ABAIXO_MS && podeLigar) acaoAquecedorNoturno(true, "abaixo_min", vpd, temp, umid);
  } else {
    aqAbaixoDesde = 0;
  }
}

void atualizarClima() {
  if (ultimaAvaliacaoClimaEm != 0 && millis() - ultimaAvaliacaoClimaEm < INTERVALO_CLIMA_MS) return;
  ultimaAvaliacaoClimaEm = millis();

  float temp, umid;
  int validas;
  amostrarClima(temp, umid, validas);  // amostra sempre, mesmo desativado, para a média estar pronta
  acompanharMudancaExterna(ctlUmidificador);
  atualizarAquecedorNoturno(temp, umid, validas);  // independe do clima do umidificador
  if (!clima.ativa) return;

  // Sem leitura do sensor: por segurança desliga na hora.
  if (isnan(tempAtual) || isnan(umidAtual) || validas == 0) {
    decidirClima(ctlUmidificador, false, true, "sem_sensor", NAN, NAN, NAN);
    return;
  }
  if (validas < AMOSTRAS_MINIMAS_CLIMA) return;  // média ainda se formando (primeiros 30 s)

  float vpd = calcularVPD(temp, umid);

  // Umidificador: liga no ponto de ligar e desliga no ponto de desligar, os dois dentro da faixa.
  // Perto do máximo usa também a leitura instantânea: a névoa no sensor só faz o VPD parecer
  // MAIS BAIXO, então ela nunca liga à toa e reage antes da média de 60 s.
  // Perto do mínimo usa só a média, para um pico de névoa no sensor não desligar à toa.
  float largura = clima.max - clima.min;
  float ligaEm = clima.max - largura * MARGEM_ACAO_FRACAO;
  float desligaEm = clima.min + largura * MARGEM_ACAO_FRACAO;
  float tetoUrgente = clima.max - largura * MARGEM_URGENTE_FRACAO;
  float pisoUrgente = clima.min + largura * MARGEM_URGENTE_FRACAO;
  float vpdAgora = calcularVPD(tempAtual, umidAtual);
  float vpdTeto = (vpdAgora > vpd) ? vpdAgora : vpd;
  bool umidificador = estadoReles[RELE_UMIDIFICADOR];
  bool deseja = umidificador, seguranca = false, urgente = false;
  const char* motivo = "ponto_desligar";
  bool podeUmidificar = umid < clima.travaUmid - FOLGA_TRAVA_UMID && umidAtual < clima.travaUmid - FOLGA_TRAVA_UMID;
  if (umid >= clima.travaUmid) { deseja = false; seguranca = true; motivo = "trava_umid"; }
  else if (vpdTeto >= tetoUrgente && podeUmidificar) { deseja = true; urgente = true; motivo = "teto"; vpd = vpdTeto; }
  else if (vpd >= ligaEm && podeUmidificar) { deseja = true; motivo = "ponto_ligar"; }
  else if (vpd <= pisoUrgente) { deseja = false; urgente = true; motivo = "piso"; }
  else if (vpd <= desligaEm) { deseja = false; motivo = "ponto_desligar"; }

  decidirClima(ctlUmidificador, deseja, seguranca && !deseja, motivo, vpd, temp, umid, urgente);
}

// ---------------- CONFIGURAÇÃO DE REDE (NVS + portal) ----------------
// Token do hardware (sd_hw_...) se houver; senão a API_KEY do secrets.h (modo legado).
const char* chaveServidor() {
  return cfgToken.length() > 0 ? cfgToken.c_str() : SECRET_HOSTINGER_API_KEY;
}

void carregarConfigRede() {
  prefs.begin("sdemetra", true);
  cfgSsid = prefs.getString("ssid", SECRET_WIFI_SSID);
  cfgSenha = prefs.getString("senha", SECRET_WIFI_PASSWORD);
  cfgUrl = prefs.getString("url", SECRET_HOSTINGER_BASE_URL);
  cfgToken = prefs.getString("token", "");
  cfgVinculo = prefs.getString("vinculo", "");
  prefs.end();
  while (cfgUrl.endsWith("/")) cfgUrl.remove(cfgUrl.length() - 1);
}

// Usa um Preferences local: também é chamada pela tarefa de rede (vínculo).
void salvarConfigRede(const char* chave, const String& valor) {
  Preferences p;
  p.begin("sdemetra", false);
  if (valor.length() > 0) p.putString(chave, valor);
  else p.remove(chave);
  p.end();
}

bool redeConfigurada() {
  return cfgSsid.length() > 0 && cfgSsid != "SUA_REDE_WIFI";
}

// Botão do OLED pressionado por 3 s durante a inicialização abre o portal.
bool botaoPortalPressionado() {
  if (digitalRead(BOTAO_OLED_PIN) != LOW) return false;
  mensagemInicializacao("Solte para", "configurar Wi-Fi");
  unsigned long inicio = millis();
  while (digitalRead(BOTAO_OLED_PIN) == LOW) {
    if (millis() - inicio >= BOTAO_PORTAL_MS) return true;
    delay(20);
  }
  return false;
}

// Portal de configuração (bloqueante, até 5 min). Grava o que foi preenchido.
void abrirPortalConfiguracao() {
  mensagemInicializacao("SmartDemetra-Setup", "Abra 192.168.4.1");
  WiFiManager wm;
  wm.setTitle("Smart Demetra");
  wm.setConfigPortalTimeout(PORTAL_TIMEOUT_S);
  wm.setConnectTimeout(20);
  wm.setBreakAfterConfig(true); // grava os campos mesmo se a rede não conectar
  WiFiManagerParameter campoUrl("url", "Endereço do painel (https://...)", cfgUrl.c_str(), 120);
  WiFiManagerParameter campoToken("token", "Token de vinculação (ou token sd_hw_)", "", 60);
  wm.addParameter(&campoUrl);
  wm.addParameter(&campoToken);

  bool salvou = false;
  wm.setSaveConfigCallback([&salvou]() { salvou = true; });
  wm.startConfigPortal(PORTAL_SSID);
  if (!salvou) {
    Serial.println("Portal fechado sem alteracoes");
    return;
  }

  if (WiFi.SSID().length() > 0) {
    salvarConfigRede("ssid", WiFi.SSID());
    salvarConfigRede("senha", WiFi.psk());
  }
  String url = String(campoUrl.getValue());
  url.trim();
  if (url.startsWith("http")) salvarConfigRede("url", url);

  String token = String(campoToken.getValue());
  token.trim();
  if (token.startsWith(TOKEN_HW_PREFIXO)) {
    salvarConfigRede("token", token);
    salvarConfigRede("vinculo", "");
  } else if (token.length() > 0) {
    token.toUpperCase();
    salvarConfigRede("vinculo", token);
  }
  carregarConfigRede();
  mensagemInicializacao("Configuracao", "salva");
  delay(1200);
}

// Troca o token de vinculação pelo token definitivo (uma vez, no primeiro contato).
// Roda na tarefa de rede: cfgUrl/cfgToken/cfgVinculo só são tocados por ela depois do setup().
void atualizarVinculoHostinger() {
  if (cfgVinculo.length() == 0 || WiFi.status() != WL_CONNECTED) return;
  if (ultimaTentativaVinculoEm != 0 && millis() - ultimaTentativaVinculoEm < RETENTATIVA_VINCULO_MS) return;
  ultimaTentativaVinculoEm = millis();

  String payload = "{";
  payload += "\"codigo\":\"" + escaparJson(cfgVinculo) + "\",";
  payload += "\"firmware\":\"" FIRMWARE_VERSAO "\",";
  payload += "\"modelo\":\"" + escaparJson(String(ESP.getChipModel())) + "\",";
  payload += "\"mac\":\"" + escaparJson(WiFi.macAddress()) + "\"";
  payload += "}";

  String resposta;
  int status = requisicaoHttps("/vincular.php", &payload, false, &resposta);

  if (status == 200) {
    JsonDocument doc;
    if (!deserializeJson(doc, resposta) && doc["token"].is<const char*>()) {
      String token = doc["token"].as<String>();
      if (token.startsWith(TOKEN_HW_PREFIXO)) {
        salvarConfigRede("token", token);
        salvarConfigRede("vinculo", "");
        cfgToken = token;
        cfgVinculo = "";
        Serial.println("Dispositivo vinculado ao painel");
        avisarOLEDPelaRede("Vinculado!");
      }
    }
  } else if (status == 403) {
    // Token de vinculação inválido ou expirado: descarta (gere outro no painel).
    salvarConfigRede("vinculo", "");
    cfgVinculo = "";
    Serial.println("Token de vinculacao invalido ou expirado");
    avisarOLEDPelaRede("Vinculo invalido");
  } else {
    Serial.printf("Vinculo: HTTP %d, tentando de novo em 30 s\n", status);
  }
}

// ---------------- WIFI / HORA ----------------
// Conexão inicial (bloqueante, só no setup).
bool conectarWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.persistent(false);
  WiFi.disconnect(true, true);
  delay(100);
  WiFi.begin(cfgSsid.c_str(), cfgSenha.c_str());

  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < WIFI_TIMEOUT_MS) {
    delay(250);
  }

  Serial.print("Status WiFi: ");
  Serial.println(static_cast<int>(WiFi.status()));
  return WiFi.status() == WL_CONNECTED;
}

// Reconexão não bloqueante com backoff.
void atualizarConexaoWiFi() {
  wl_status_t statusAtual = WiFi.status();

  if (statusAtual == WL_CONNECTED) {
    if (!wifiConectado) {
      wifiConectado = true;
      wifiDesconectadoDesde = 0;
      Serial.println("WiFi reconectado");
    }
    return;
  }

  if (wifiConectado) {
    wifiConectado = false;
    wifiDesconectadoDesde = millis();
    Serial.println("WiFi desconectado");
  } else if (wifiDesconectadoDesde == 0) {
    wifiDesconectadoDesde = millis();
  }

  unsigned long tempoDesconectado = millis() - wifiDesconectadoDesde;
  unsigned long intervaloAtual = tempoDesconectado < JANELA_WIFI_INICIAL_MS
    ? RETENTATIVA_WIFI_INICIAL_MS
    : RETENTATIVA_WIFI_POSTERIOR_MS;

  if (millis() - ultimaTentativaWiFi < intervaloAtual) {
    return;
  }

  ultimaTentativaWiFi = millis();
  // Uma tentativa em andamento não é interrompida pela seguinte: as primeiras só pedem a conexão de
  // novo. Só depois de TENTATIVAS_WIFI_ANTES_DE_REINICIAR_RADIO seguidas sem sucesso o rádio é
  // desligado e religado (antes isso acontecia a cada 5 s, abortando conexões lentas).
  static int tentativasWiFiSeguidas = 0;
  tentativasWiFiSeguidas++;
  WiFi.mode(WIFI_STA);
  if (tentativasWiFiSeguidas % TENTATIVAS_WIFI_ANTES_DE_REINICIAR_RADIO == 0) {
    Serial.println("Tentando reconectar WiFi (reiniciando o radio)...");
    WiFi.disconnect(true, true);
    delay(100);
  } else {
    Serial.println("Tentando reconectar WiFi...");
    WiFi.disconnect(false, false);
  }
  WiFi.begin(cfgSsid.c_str(), cfgSenha.c_str());
}

const char* SERVIDORES_NTP[] = {
  "pool.ntp.org", "time.google.com", "a.st1.ntp.br", "time.windows.com"
};
const int TOTAL_SERVIDORES_NTP = sizeof(SERVIDORES_NTP) / sizeof(SERVIDORES_NTP[0]);
int indiceServidorNTP = 0;

// Pede a hora ao par de servidores da vez (não espera a resposta).
void iniciarNTP() {
  const char* servidorPrimario = SERVIDORES_NTP[indiceServidorNTP % TOTAL_SERVIDORES_NTP];
  const char* servidorSecundario = SERVIDORES_NTP[(indiceServidorNTP + 1) % TOTAL_SERVIDORES_NTP];

  Serial.print("NTP: tentando sincronizar com ");
  Serial.print(servidorPrimario);
  Serial.print(" / ");
  Serial.println(servidorSecundario);

  configTime(GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC, servidorPrimario, servidorSecundario);
}

void falhaNTP() {
  Serial.println("NTP: falhou (timeout). Se isso se repetir com todos os servidores, "
                  "a rede provavelmente bloqueia a porta UDP 123 (comum em redes "
                  "corporativas/escolares) - teste com outra rede (ex: hotspot do celular).");
  indiceServidorNTP++; // roda para outro par de servidores na próxima tentativa
}

void concluirNTP(struct tm& timeinfo);

// Versão bloqueante (só no setup). Alterna pares de servidores a cada falha; ajusta o RTC.
bool sincronizarHoraNTP() {
  if (!wifiConectado) {
    return false;
  }

  iniciarNTP();

  struct tm timeinfo;
  unsigned long inicio = millis();
  while (!getLocalTime(&timeinfo, 0) && millis() - inicio < NTP_TIMEOUT_MS) {
    delay(250);
  }

  if (!getLocalTime(&timeinfo, 0)) {
    falhaNTP();
    return false;
  }

  concluirNTP(timeinfo);
  return true;
}

// Hora recebida: mostra no serial, ajusta o RTC e passa a usar o relógio do ESP32.
void concluirNTP(struct tm& timeinfo) {
  char bufferHora[32];
  snprintf(bufferHora, sizeof(bufferHora), "%04d-%02d-%02d %02d:%02d:%02d",
    timeinfo.tm_year + 1900, timeinfo.tm_mon + 1, timeinfo.tm_mday,
    timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
  Serial.print("NTP: sincronizado com sucesso -> ");
  Serial.println(bufferHora);

  if (rtcDisponivel) {
    rtc.adjust(DateTime(
      timeinfo.tm_year + 1900,
      timeinfo.tm_mon + 1,
      timeinfo.tm_mday,
      timeinfo.tm_hour,
      timeinfo.tm_min,
      timeinfo.tm_sec
    ));
    Serial.println("NTP: RTC ajustado com a hora sincronizada");
  }

  horaSincronizada = true;
}

// Repete o NTP até a primeira sincronização, sem travar o loop(): pede a hora
// e confere a cada volta se ela chegou, até NTP_TIMEOUT_MS.
bool ntpEmAndamento = false;
unsigned long ntpIniciadoEm = 0;
void atualizarSincronizacaoHora() {
  if (horaSincronizada || !wifiConectado) {
    ntpEmAndamento = false;
    return;
  }

  if (!ntpEmAndamento) {
    if (millis() - ultimaTentativaNTP < RETENTATIVA_NTP_MS) return;
    ultimaTentativaNTP = millis();
    iniciarNTP();
    ntpEmAndamento = true;
    ntpIniciadoEm = millis();
    return;
  }

  struct tm timeinfo;
  if (getLocalTime(&timeinfo, 0)) {
    ntpEmAndamento = false;
    concluirNTP(timeinfo);
    atualizarOLED = true;
  } else if (millis() - ntpIniciadoEm >= NTP_TIMEOUT_MS) {
    ntpEmAndamento = false;
    falhaNTP();
  }
}

// Hora atual: relógio do ESP32 (após NTP) > RTC (ano >= 2024) > data fixa.
DateTime obterAgora() {
  if (horaSincronizada) {
    time_t agoraEpoch = time(nullptr);
    if (agoraEpoch > 100000) {
      // time() devolve UTC e DateTime(time_t) não aplica fuso: soma o offset aqui.
      return DateTime((uint32_t)(agoraEpoch + GMT_OFFSET_SEC + DAYLIGHT_OFFSET_SEC));
    }
  }

  if (rtcDisponivel) {
    DateTime agoraRTC = rtc.now();

    if (agoraRTC.year() >= 2024) {
      return agoraRTC;
    }
  }

  return DateTime(2026, 1, 1, 0, 0, 0);
}

// "AAAA-MM-DD HH:MM:SS" para os payloads da Hostinger.
String obterTimestampAtual() {
  DateTime now = obterAgora();
  char buffer[32];
  snprintf(
    buffer,
    sizeof(buffer),
    "%04d-%02d-%02d %02d:%02d:%02d",
    now.year(),
    now.month(),
    now.day(),
    now.hour(),
    now.minute(),
    now.second()
  );
  return String(buffer);
}

String valorJsonFloat(float valor, int casas) {
  return isnan(valor) ? String("null") : String(valor, casas);
}

String escaparJson(const String& valor) {
  String saida = "";
  saida.reserve(valor.length() + 8);

  for (int i = 0; i < valor.length(); i++) {
    char c = valor[i];
    if (c == '\\' || c == '"') {
      saida += '\\';
      saida += c;
    } else if (c == '\n') {
      saida += "\\n";
    } else if (c == '\r') {
      saida += "\\r";
    } else {
      saida += c;
    }
  }

  return saida;
}

// ===================== REDE: HTTPS reaproveitado (tarefa de rede) =====================
// Uma única conexão TLS com a Hostinger, mantida aberta entre as requisições (keep-alive).
// Antes cada requisição abria uma conexão nova (0,5 a 2 s de negociação no ESP32).
// O HTTPClient também é global: o destrutor dele fecharia a conexão.
WiFiClientSecure clienteHttps;
HTTPClient httpRede;
bool httpsPreparado = false;

// POST (corpo != nullptr) ou GET em cfgUrl + endpoint. Devolve o status HTTP (<= 0 = falha de rede).
// Se a conexão guardada tiver sido fechada pelo servidor, tenta de novo uma vez com uma conexão nova.
int requisicaoHttps(const char* endpoint, const String* corpo, bool comChave, String* resposta) {
  if (WiFi.status() != WL_CONNECTED) return -1;
  if (!httpsPreparado) {
    clienteHttps.setInsecure(); // HTTPS sem fixar certificado, mais simples para hospedagem compartilhada.
    clienteHttps.setHandshakeTimeout(15); // padrão de 120 s seguraria a tarefa de rede
    httpRede.setReuse(true);
    httpsPreparado = true;
  }

  String url = cfgUrl + endpoint;
  int status = -1;
  for (int tentativa = 0; tentativa < 2; tentativa++) {
    ultimaVoltaTarefaRedeEm = millis(); // uma requisição longa não é "tarefa travada"
    if (!httpRede.begin(clienteHttps, url)) {
      Serial.println("Hostinger: falha ao iniciar HTTP");
      return -1;
    }
    httpRede.setTimeout(HOSTINGER_HTTP_TIMEOUT_MS);
    if (comChave) httpRede.addHeader("X-API-Key", chaveServidor());
    if (corpo) {
      httpRede.addHeader("Content-Type", "application/json");
      status = httpRede.POST(*corpo);
    } else {
      status = httpRede.GET();
    }
    if (status > 0) {
      if (resposta) *resposta = httpRede.getString();
      httpRede.end();
      ultimaRespostaServidorEm = millis();
      falhasSeguidasServidor = 0;
      return status;
    }
    // Falha de rede (ex.: o servidor fechou a conexão parada): descarta e tenta de novo.
    httpRede.end();
    clienteHttps.stop();
  }
  falhasSeguidasServidor = falhasSeguidasServidor + 1;
  Serial.printf("Hostinger: sem resposta em %s (%s) | heap livre %u, maior bloco %u\n",
                endpoint, HTTPClient::errorToString(status).c_str(),
                (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
  return status;
}

bool enviarJsonHostinger(const char* endpoint, const String& payload) {
  int status = requisicaoHttps(endpoint, &payload, true, nullptr);
  bool ok = status >= 200 && status < 300;
  if (!ok) {
    Serial.print("Hostinger: erro HTTP ");
    Serial.print(status);
    Serial.print(" em ");
    Serial.println(endpoint);
  }
  return ok;
}

// ===================== loop() -> rede =====================
// Monta a leitura no loop() (lê os sensores e o RTC no próprio núcleo) e deixa na
// caixa de correio; a tarefa de rede envia quando puder.
void enviarLeituraHostinger() {
  String payload = "{";
  payload += "\"timestamp\":\"" + escaparJson(obterTimestampAtual()) + "\",";
  payload += "\"temp_interna\":" + valorJsonFloat(tempAtual, 1) + ",";
  payload += "\"umid_interna\":" + valorJsonFloat(umidAtual, 0) + ",";
  payload += "\"temp_externa\":" + valorJsonFloat(tempExterna, 1) + ",";
  payload += "\"umid_externa\":" + valorJsonFloat(umidExterna, 0) + ",";
  payload += "\"solo_percentual\":" + (soloValido ? String(soloPercentual) : String("null")) + ",";
  payload += "\"agua_distancia_cm\":" + valorJsonFloat(aguaDistanciaCm, 1) + ",";
  payload += "\"agua_litros\":" + valorJsonFloat(aguaLitros, 1) + ",";
  payload += "\"agua_percentual\":" + (isnan(aguaPercentual) ? String("null") : String((int)roundf(aguaPercentual))) + ",";
  // Status do dispositivo (opcionais: o servidor aceita leituras sem eles).
  payload += "\"firmware\":\"" FIRMWARE_VERSAO "\",";
  payload += "\"modelo\":\"" + escaparJson(String(ESP.getChipModel())) + "\",";
  payload += "\"mac\":\"" + escaparJson(WiFi.macAddress()) + "\",";
  payload += "\"rssi\":" + String(WiFi.RSSI()) + ",";
  payload += "\"uptime\":" + String((unsigned long)(millis() / 1000UL));
  payload += "}";

  TravaRede trava;
  leituraParaEnviar = payload;
  temLeituraParaEnviar = true;
}

void enfileirarComandoHostinger(const char* tipo, const char* alvo, const String& valor, const char* origem) {
  String payload = "{";
  payload += "\"timestamp\":\"" + escaparJson(obterTimestampAtual()) + "\",";
  payload += "\"tipo\":\"" + escaparJson(tipo) + "\",";
  payload += "\"alvo\":\"" + escaparJson(alvo) + "\",";
  payload += "\"valor\":\"" + escaparJson(valor) + "\",";
  payload += "\"origem\":\"" + escaparJson(origem) + "\"";
  payload += "}";

  TravaRede trava;
  if (filaComandosTotal >= HOSTINGER_FILA_COMANDOS_MAX) {
    filaComandosInicio = (filaComandosInicio + 1) % HOSTINGER_FILA_COMANDOS_MAX;
    filaComandosTotal--;
    Serial.println("Hostinger: fila de comandos cheia, descartando comando antigo");
  }

  filaComandosHostinger[filaComandosFim] = payload;
  filaComandosFim = (filaComandosFim + 1) % HOSTINGER_FILA_COMANDOS_MAX;
  filaComandosTotal++;
}

// Estado atual a cada 5 s para a Hostinger (estado_atual.php). É o que deixa o painel
// "ao vivo" sem nenhum serviço extra. Vai pela mesma conexão HTTPS, que fica aberta.
void atualizarEstadoHostinger() {
  if (millis() - ultimoEstadoHostingerEm < INTERVALO_ESTADO_HOSTINGER_MS) return;
  ultimoEstadoHostingerEm = millis();
  String json = montarJsonEstado();
  TravaRede trava;
  estadoParaHostinger = json;
  temEstadoParaHostinger = true;
}

// JSON do estado atual: mesmos nomes de campo das leituras do banco, mais fase, luz e relés.
// Montado no loop() (núcleo 1), que é dono dos sensores, dos relés e do RTC.
String montarJsonEstado() {
  float vpd = (isnan(tempAtual) || isnan(umidAtual)) ? NAN : calcularVPD(tempAtual, umidAtual);
  String json = "{";
  json += "\"dispositivo_timestamp\":\"" + escaparJson(obterTimestampAtual()) + "\",";
  json += "\"temp_interna\":" + valorJsonFloat(tempAtual, 1) + ",";
  json += "\"umid_interna\":" + valorJsonFloat(umidAtual, 0) + ",";
  json += "\"temp_externa\":" + valorJsonFloat(tempExterna, 1) + ",";
  json += "\"umid_externa\":" + valorJsonFloat(umidExterna, 0) + ",";
  json += "\"vpd\":" + valorJsonFloat(vpd, 2) + ",";
  json += "\"solo_percentual\":" + (soloValido ? String(soloPercentual) : String("null")) + ",";
  json += "\"agua_distancia_cm\":" + valorJsonFloat(aguaDistanciaCm, 1) + ",";
  json += "\"agua_litros\":" + valorJsonFloat(aguaLitros, 1) + ",";
  json += "\"agua_percentual\":" + (isnan(aguaPercentual) ? String("null") : String((int)roundf(aguaPercentual))) + ",";
  json += "\"modo_cultivo\":\"" + String(modoAtual == FLORACAO ? "floracao" : "vegetativo") + "\",";
  json += "\"luz_controle\":\"" + String(modoControleLuz == LUZ_AUTOMATICA ? "auto" : (modoControleLuz == LUZ_MANUAL_LIGADA ? "ligada" : "desligada")) + "\",";
  json += "\"aquecedor_noturno\":" + String(aqNoturnoAtivo ? 1 : 0) + ",";
  json += "\"caixa_auto\":\"" + valorCaixaAuto() + "\",";
  json += "\"reles\":{";
  for (int i = 0; i < TOTAL_RELES; i++) {
    if (i) json += ",";
    json += "\"" + escaparJson(nomeReleControle(i)) + "\":" + (estadoReles[i] ? "1" : "0");
  }
  json += "}";
  json += "}";
  return json;
}

// ===================== rede -> loop() =====================
// Comandos do painel chegam pela tarefa de rede e são aplicados aqui, no núcleo 1,
// junto com o resto da lógica dos relés (nada de mexer em relé pelo núcleo 0).
void processarComandosRemotos() {
  ComandoRemoto c;
  while (xQueueReceive(filaComandosRemotos, &c, 0) == pdTRUE) {
    aplicarComandoRemotoWeb(String(c.tipo), String(c.alvo), String(c.valor));
  }
}

void avisarOLEDPelaRede(const char* texto) {
  TravaRede trava;
  strlcpy(mensagemRedeOLED, texto, sizeof(mensagemRedeOLED));
  temMensagemRedeOLED = true;
}

void mostrarMensagemDaRede() {
  char texto[sizeof(mensagemRedeOLED)];
  {
    TravaRede trava;
    if (!temMensagemRedeOLED) return;
    strlcpy(texto, mensagemRedeOLED, sizeof(texto));
    temMensagemRedeOLED = false;
  }
  mostrarMensagemTemporaria(texto, 2500);
}

// ===================== tarefa de rede (núcleo 0) =====================
void atualizarFilaComandosHostinger() {
  if (millis() - ultimoEnvioComandoHostingerEm < esperaEnvioComandoMs) return;

  String payload;
  {
    TravaRede trava;
    if (filaComandosTotal <= 0) return;
    payload = filaComandosHostinger[filaComandosInicio];
  }

  int status = requisicaoHttps("/registrar_comando.php", &payload, true, nullptr);
  ultimoEnvioComandoHostingerEm = millis();
  bool enviado = status >= 200 && status < 300;
  // 400/422: o servidor recusou ESTE evento (JSON ou campos inválidos) e vai recusar sempre.
  // Descarta para não travar a fila: antes o primeiro evento recusado bloqueava todos os seguintes.
  bool recusado = status == 400 || status == 422;
  if (!enviado && !recusado) {
    // Rede fora, erro 500 ou token recusado (401): o evento fica na fila e a próxima tentativa espera.
    esperaEnvioComandoMs = ESPERA_APOS_FALHA_COMANDO_MS;
    Serial.printf("Hostinger: erro HTTP %d em /registrar_comando.php (nova tentativa em %lu s)\n",
                  status, ESPERA_APOS_FALHA_COMANDO_MS / 1000UL);
    return;
  }
  esperaEnvioComandoMs = INTERVALO_ENVIO_COMANDOS_HOSTINGER_MS;
  if (recusado) Serial.printf("Hostinger: evento recusado pelo servidor (HTTP %d), descartado\n", status);

  // Tira da fila só depois de enviado (ou recusado). Se a fila transbordou enquanto enviava,
  // o item já foi descartado pelo enfileirar e não há o que tirar.
  TravaRede trava;
  if (filaComandosTotal > 0 && filaComandosHostinger[filaComandosInicio] == payload) {
    filaComandosHostinger[filaComandosInicio] = "";
    filaComandosInicio = (filaComandosInicio + 1) % HOSTINGER_FILA_COMANDOS_MAX;
    filaComandosTotal--;
  }
}

void atualizarEnvioEstadoRede() {
  String payload;
  {
    TravaRede trava;
    if (!temEstadoParaHostinger) return;
    payload = estadoParaHostinger;
    temEstadoParaHostinger = false;
  }
  // Estado perdido não é reenviado: o próximo vem em 5 s.
  enviarJsonHostinger("/estado_atual.php", payload);
}

void atualizarEnvioLeituraRede() {
  String payload;
  {
    TravaRede trava;
    if (!temLeituraParaEnviar) return;
    payload = leituraParaEnviar;
    temLeituraParaEnviar = false;
  }
  // Uma leitura perdida não é reenviada: a próxima chega em 20 s.
  enviarJsonHostinger("/registrar_leitura.php", payload);
}

// ===================== ATUALIZAÇÃO REMOTA DO FIRMWARE (OTA) =====================
// O painel envia o .bin ao servidor (firmware.php) e enfileira o comando "ota", alvo "firmware",
// valor "id;md5;versao". O loop() recebe o comando, fecha a entrada de água e passa o pedido à
// tarefa de rede, que baixa /firmware_baixar.php?id=ID (com o token), grava na outra partição de
// aplicativo (default_8MB.csv: duas de 3,1 MB), confere o MD5 e reinicia. Enquanto baixa, o loop()
// segue controlando luz, clima e relés normalmente.
// Segurança:
//   - só grava se o arquivo tiver o tamanho anunciado e o MD5 bater; senão descarta e segue na versão atual;
//   - a versão nova só é confirmada (esp_ota_mark_app_valid_cancel_rollback) depois da primeira resposta do
//     servidor. Se ela travar ou reiniciar antes disso, o bootloader volta para a versão anterior
//     (quando o bootloader do core tem rollback; sem ele, a confirmação não faz nada).
// Eventos (tipo "dispositivo", alvo "ota"): ota_iniciada:<versao>, ota_falhou:<motivo>,
// ota_instalada:<versao> e ota_revertida:<versao pedida> (estes dois depois do reinício).
struct PedidoOta {
  volatile bool pendente;
  int id;
  char md5[33];
  char versao[21];
};
PedidoOta pedidoOta = { false, 0, "", "" };
volatile int otaProgresso = -1;      // 0-100 durante a gravação (mostrado no OLED pelo loop)
// Falha vista pela tarefa de rede, registrada pelo loop() (enfileirar evento lê o RTC, que é do loop()).
char otaFalhaMotivo[32] = "";
volatile bool otaFalhaPendente = false;
bool otaConfirmarPendente = false;   // versão nova esperando a 1ª resposta do servidor
const unsigned long OTA_SEM_DADOS_MS = 20000;  // download parado por 20 s: desiste

// Sem isto o core confirmaria a versão nova logo ao ligar; confirmamos depois de falar com o servidor.
extern "C" bool verifyRollbackLater() { return true; }

bool hex32Valido(const char* t) {
  if (strlen(t) != 32) return false;
  for (int i = 0; i < 32; i++) if (!isxdigit((unsigned char)t[i])) return false;
  return true;
}

// loop(): comando "ota" do painel.
void pedirOtaRemoto(const String& valor) {
  int id = 0;
  char md5[40] = "", versao[24] = "";
  if (sscanf(valor.c_str(), "%d;%39[^;];%23s", &id, md5, versao) != 3 || id <= 0 || !hex32Valido(md5)) {
    Serial.println("Hostinger: comando ota invalido: " + valor);
    return;
  }
  if (pedidoOta.pendente) return;  // já baixando
  if (strcmp(versao, FIRMWARE_VERSAO) == 0) {
    enfileirarComandoHostinger("dispositivo", "ota", String("ota_falhou:mesma_versao"), "ota");
    return;
  }
  acionarEntradaAgua(false, "ota");  // nada de água aberta durante a atualização e o reinício
  pedidoOta.id = id;
  strlcpy(pedidoOta.md5, md5, sizeof(pedidoOta.md5));
  strlcpy(pedidoOta.versao, versao, sizeof(pedidoOta.versao));
  otaProgresso = 0;
  enfileirarComandoHostinger("dispositivo", "ota", String("ota_iniciada:") + versao, "ota");
  __sync_synchronize();  // id, md5 e versão gravados antes da tarefa de rede (outro núcleo) ver o pedido
  pedidoOta.pendente = true;
  mostrarMensagemTemporaria("Atualizando firmware", 3000);
  Serial.printf("OTA: pedido da versao %s (arquivo %d)\n", versao, id);
}

// loop(): mostra o andamento no OLED a cada 10% e registra uma falha vinda da tarefa de rede.
void mostrarProgressoOta() {
  if (otaFalhaPendente) {
    String motivo;
    {
      TravaRede trava;
      motivo = otaFalhaMotivo;
      otaFalhaPendente = false;
    }
    enfileirarComandoHostinger("dispositivo", "ota", "ota_falhou:" + motivo, "ota");
    mostrarMensagemTemporaria("Firmware: falhou", 4000);
  }
  static int ultimoMostrado = -1;
  int p = otaProgresso;
  if (p < 0) { ultimoMostrado = -1; return; }
  if (p / 10 == ultimoMostrado / 10 && ultimoMostrado >= 0) return;
  ultimoMostrado = p;
  mostrarMensagemTemporaria("Firmware " + String(p) + "%", 5000);
}

void falharOta(const char* motivo) {
  Serial.printf("OTA: falhou (%s); seguindo na versao %s\n", motivo, FIRMWARE_VERSAO);
  if (Update.isRunning()) Update.abort();
  httpRede.end();
  clienteHttps.stop();  // a conexão pode ter ficado no meio do arquivo
  otaProgresso = -1;
  {
    TravaRede trava;
    strlcpy(otaFalhaMotivo, motivo, sizeof(otaFalhaMotivo));
    otaFalhaPendente = true;
  }
  pedidoOta.pendente = false;
}

// Tarefa de rede: baixa e grava. Só volta se falhar; no sucesso reinicia o ESP32.
void executarOta() {
  atualizarFilaComandosHostinger();  // manda o "ota_iniciada" (enfileirado pelo loop) antes de começar

  char endpoint[48];
  snprintf(endpoint, sizeof(endpoint), "/firmware_baixar.php?id=%d", pedidoOta.id);
  ultimaVoltaTarefaRedeEm = millis();
  if (!httpRede.begin(clienteHttps, cfgUrl + endpoint)) { falharOta("conexao"); return; }
  httpRede.setTimeout(15000);
  httpRede.addHeader("X-API-Key", chaveServidor());
  int status = httpRede.GET();
  if (status != 200) { falharOta(status > 0 ? "http" : "sem_resposta"); return; }
  ultimaRespostaServidorEm = millis();

  int tamanho = httpRede.getSize();
  const esp_partition_t* destino = esp_ota_get_next_update_partition(nullptr);
  if (tamanho <= 0 || !destino || (uint32_t)tamanho > destino->size) { falharOta("tamanho"); return; }
  if (!Update.begin(tamanho, U_FLASH)) { falharOta("espaco"); return; }
  if (!Update.setMD5(pedidoOta.md5)) { falharOta("md5"); return; }

  WiFiClient* fluxo = httpRede.getStreamPtr();
  static uint8_t bloco[2048];
  int gravado = 0;
  unsigned long ultimoDadoEm = millis();
  while (gravado < tamanho) {
    ultimaVoltaTarefaRedeEm = millis();  // para o vigia, a tarefa está viva
    int disponivel = fluxo->available();
    if (disponivel > 0) {
      int n = fluxo->readBytes(bloco, min((int)sizeof(bloco), min(disponivel, tamanho - gravado)));
      if (n <= 0) continue;
      if ((int)Update.write(bloco, n) != n) { falharOta("gravacao"); return; }
      gravado += n;
      ultimoDadoEm = millis();
      ultimaRespostaServidorEm = ultimoDadoEm;  // download andando = servidor respondendo
      otaProgresso = (int)((int64_t)gravado * 100 / tamanho);
    } else {
      if (!fluxo->connected() || millis() - ultimoDadoEm > OTA_SEM_DADOS_MS) { falharOta("download_incompleto"); return; }
      vTaskDelay(pdMS_TO_TICKS(2));
    }
  }
  if (!Update.end()) {
    falharOta(Update.getError() == UPDATE_ERROR_MD5 ? "md5" : "gravacao");
    return;
  }
  httpRede.end();

  Preferences p;
  p.begin("ota", false);
  p.putString("alvo", pedidoOta.versao);
  p.end();
  Serial.printf("OTA: versao %s gravada (%d bytes). Reiniciando...\n", pedidoOta.versao, tamanho);
  otaProgresso = 100;
  atualizarFilaComandosHostinger();  // manda o que ainda estiver na fila
  delay(500);
  ESP.restart();
}

// setup(): depois de uma atualização, informa se a versão nova ficou ou se voltou a anterior.
void conferirOtaAoLigar() {
  Serial.println(FIRMWARE_MARCA);
  const esp_partition_t* rodando = esp_ota_get_running_partition();
  esp_ota_img_states_t estado;
  otaConfirmarPendente = rodando && esp_ota_get_state_partition(rodando, &estado) == ESP_OK &&
                         estado == ESP_OTA_IMG_PENDING_VERIFY;
  Preferences p;
  p.begin("ota", false);
  String alvo = p.getString("alvo", "");
  if (alvo.length() > 0) p.remove("alvo");
  p.end();
  if (alvo.length() == 0) return;
  if (alvo == FIRMWARE_VERSAO) {
    enfileirarComandoHostinger("dispositivo", "ota", "ota_instalada:" + alvo, "ota");
  } else {
    enfileirarComandoHostinger("dispositivo", "ota", "ota_revertida:" + alvo, "ota");
  }
}

// Tarefa de rede: confirma a versão nova na primeira resposta do servidor.
void confirmarOtaSePreciso() {
  if (!otaConfirmarPendente || ultimaRespostaServidorEm == 0) return;
  otaConfirmarPendente = false;
  esp_err_t r = esp_ota_mark_app_valid_cancel_rollback();
  Serial.printf("OTA: versao %s confirmada (%s)\n", FIRMWARE_VERSAO, r == ESP_OK ? "ok" : esp_err_to_name(r));
}

void atualizarComandosPendentesHostinger();

void tarefaRede(void* parametro) {
  (void)parametro;
  for (;;) {
    ultimaVoltaTarefaRedeEm = millis();
    if (WiFi.status() == WL_CONNECTED) {
      if (pedidoOta.pendente) executarOta();  // só volta se falhar
      confirmarOtaSePreciso();
      atualizarVinculoHostinger();
      atualizarFilaComandosHostinger(); // eventos primeiro: o painel confirma os comandos por eles
      atualizarEnvioEstadoRede();
      atualizarEnvioLeituraRede();
      atualizarComandosPendentesHostinger();
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void iniciarTarefaRede() {
  filaComandosRemotos = xQueueCreate(FILA_COMANDOS_REMOTOS_MAX, sizeof(ComandoRemoto));
  ultimaVoltaTarefaRedeEm = millis();
  vigiaReferenciaEm = millis();
  xTaskCreatePinnedToCore(tarefaRede, "rede", TAREFA_REDE_PILHA, nullptr,
                          TAREFA_REDE_PRIORIDADE, nullptr, TAREFA_REDE_NUCLEO);
  tarefaRedeIniciada = true;
}

// ===================== vigia da conexão (loop) =====================
void reiniciarPeloVigia(uint32_t motivo, unsigned long semRespostaSeg) {
  vigiaMarcador = VIGIA_MARCADOR;
  vigiaReiniciosSeguidos = vigiaReiniciosSeguidos + 1;
  vigiaMotivo = motivo;
  vigiaSemRespostaSeg = semRespostaSeg;
  Serial.printf("VIGIA: %s ha %lu s - reiniciando o ESP32 (reinicio seguido n. %u)\n",
                motivo == 2 ? "tarefa de rede parada" : "sem resposta do servidor",
                semRespostaSeg, (unsigned)vigiaReiniciosSeguidos);
  Serial.flush();
  delay(200);
  ESP.restart();
}

// No boot: lê o motivo deixado pelo vigia e avisa o painel (o evento sai quando a rede voltar).
void iniciarVigiaRede() {
  if (vigiaMarcador != VIGIA_MARCADOR) { // primeiro boot ou falta de energia: memória com lixo
    vigiaMarcador = VIGIA_MARCADOR;
    vigiaReiniciosSeguidos = 0;
    vigiaMotivo = 0;
    vigiaSemRespostaSeg = 0;
    return;
  }
  // Reinício pelo watchdog do loop (o controle travou): avisa o painel.
  esp_reset_reason_t motivoReset = esp_reset_reason();
  if (motivoReset == ESP_RST_TASK_WDT || motivoReset == ESP_RST_INT_WDT || motivoReset == ESP_RST_WDT) {
    Serial.printf("VIGIA: este boot veio do watchdog (motivo %d) - o loop travou\n", (int)motivoReset);
    enfileirarComandoHostinger("dispositivo", "conexao", "recuperacao:loop:0", "vigia");
  }
  if (vigiaMotivo != 0) {
    Serial.printf("VIGIA: este boot foi um reinicio automatico (motivo %u, %u s sem resposta)\n",
                  (unsigned)vigiaMotivo, (unsigned)vigiaSemRespostaSeg);
    String valor = String(vigiaMotivo == 2 ? "recuperacao:travada:" : "recuperacao:reinicio:") + String(vigiaSemRespostaSeg);
    enfileirarComandoHostinger("dispositivo", "conexao", valor, "vigia");
    vigiaMotivo = 0;
  }
}

void atualizarVigiaRede() {
  unsigned long agora = millis();

  // O servidor respondeu: zera a sequência de reinícios.
  if (ultimaRespostaServidorEm != 0 && vigiaReiniciosSeguidos != 0) vigiaReiniciosSeguidos = 0;

  if (agora - ultimoStatusRedeSerialEm >= STATUS_REDE_SERIAL_MS) {
    ultimoStatusRedeSerialEm = agora;
    unsigned long ref = ultimaRespostaServidorEm;
    Serial.printf("Rede: WiFi %s (%d dBm) | ultima resposta do servidor %s%lu s | falhas seguidas %u | heap livre %u, maior bloco %u\n",
                  wifiConectado ? "ok" : "desconectado", wifiConectado ? WiFi.RSSI() : 0,
                  ref ? "ha " : "nunca, ", ref ? (agora - ref) / 1000 : agora / 1000,
                  (unsigned)falhasSeguidasServidor, (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
  }

  if (agora - ultimaVerificacaoVigiaEm < VIGIA_INTERVALO_MS) return;
  ultimaVerificacaoVigiaEm = agora;
  if (!tarefaRedeIniciada) return;

  // Tarefa de rede presa numa chamada (nenhuma passa de ~45 s com os timeouts).
  unsigned long voltaRede = ultimaVoltaTarefaRedeEm;
  if (agora - voltaRede > VIGIA_TAREFA_TRAVADA_MS) reiniciarPeloVigia(2, (agora - voltaRede) / 1000);

  // Wi-Fi caído é com o atualizarConexaoWiFi(); sem servidor configurado não há o que vigiar.
  // A queda provocada pelo próprio vigia não zera a contagem (senão nunca chegaria aos 10 min);
  // só uma queda real (mais de 1 min depois da reconexão forçada) recomeça a contagem.
  if (!wifiConectado || cfgUrl.length() == 0) {
    bool quedaDoVigia = ultimaReconexaoForcadaEm != 0 && agora - ultimaReconexaoForcadaEm < 60000UL;
    if (!quedaDoVigia) vigiaReferenciaEm = agora;
    return;
  }

  unsigned long resposta = ultimaRespostaServidorEm;
  unsigned long base = (resposta != 0 && (long)(resposta - vigiaReferenciaEm) > 0) ? resposta : vigiaReferenciaEm;
  unsigned long semResposta = agora - base;
  unsigned long limiteReinicio = vigiaReiniciosSeguidos >= VIGIA_REINICIOS_ANTES_DE_ESPACAR
    ? VIGIA_REINICIAR_ESPACADO_MS : VIGIA_REINICIAR_MS;

  if (semResposta >= limiteReinicio) {
    reiniciarPeloVigia(1, semResposta / 1000);
  } else if (semResposta >= VIGIA_RECONECTAR_WIFI_MS &&
             (ultimaReconexaoForcadaEm == 0 || agora - ultimaReconexaoForcadaEm >= VIGIA_RECONECTAR_WIFI_MS)) {
    ultimaReconexaoForcadaEm = agora;
    Serial.printf("VIGIA: WiFi conectado mas sem resposta do servidor ha %lu s - reconectando o WiFi\n", semResposta / 1000);
    enfileirarComandoHostinger("dispositivo", "conexao", "recuperacao:wifi:" + String(semResposta / 1000), "vigia");
    WiFi.disconnect(); // atualizarConexaoWiFi() percebe e reconecta em seguida
  }
}

// Aplica um comando da fila do dashboard (mesmo tipo/alvo/valor de enviar_comando.php).
void aplicarComandoRemotoWeb(const String& tipo, const String& alvo, const String& valor) {
  if (tipo == "rele") {
    int indiceRele = -1;
    for (int i = 0; i < TOTAL_RELES_MANUAIS; i++) {
      if (String(nomeReleControle(RELES_MANUAIS[i])) == alvo) {
        indiceRele = RELES_MANUAIS[i];
        break;
      }
    }
    if (indiceRele < 0) {
      Serial.println("Hostinger: comando remoto com rele desconhecido: " + alvo);
      return;
    }
    aplicarComandoRele(indiceRele, valor == "ligado" ? 1 : 0);
  } else if (tipo == "modo_cultivo") {
    definirModoCultivoRemoto(valor == "floracao" ? FLORACAO : VEGETACAO);
  } else if (tipo == "luz_manual") {
    ModoControleLuz novoModo = LUZ_AUTOMATICA;
    if (valor == "ligada") novoModo = LUZ_MANUAL_LIGADA;
    else if (valor == "desligada") novoModo = LUZ_MANUAL_DESLIGADA;
    definirModoControleLuzRemoto(novoModo);
  } else if (tipo == "acesso") {
    liberarAcessoRemoto();
  } else if (tipo == "luz_duracao") {
    definirDuracaoLuzRemoto(valor.toInt());
  } else if (tipo == "clima_vpd") {
    definirClimaRemoto(valor);
  } else if (tipo == "aquecedor_noturno") {
    definirAquecedorNoturnoRemoto(valor);
  } else if (tipo == "caixa_auto") {
    definirCaixaAutoRemoto(valor);
  } else if (tipo == "ota" && alvo == "firmware") {
    pedirOtaRemoto(valor);
  } else if (tipo == "fotoperiodo") {
    // valor = "HH:MM" (início da luz); a duração vem do modo.
    int h = -1, m = -1;
    if (valor.length() != 5 || valor.charAt(2) != ':' || sscanf(valor.c_str(), "%d:%d", &h, &m) != 2 ||
        h < 0 || h > 23 || m < 0 || m > 59) {
      Serial.println("Hostinger: horario de fotoperiodo invalido: " + valor);
      return;
    }
    if (alvo == "vegetativo") definirFotoperiodoRemoto(VEGETACAO, h * 60 + m);
    else if (alvo == "floracao") definirFotoperiodoRemoto(FLORACAO, h * 60 + m);
    else Serial.println("Hostinger: modo de fotoperiodo desconhecido: " + alvo);
  } else {
    Serial.println("Hostinger: tipo de comando remoto desconhecido: " + tipo);
  }
}

// Polling da fila do dashboard. O servidor marca como entregue na mesma
// resposta (pode perder um comando se a rede cair no meio).
void atualizarComandosPendentesHostinger() {
  if (millis() - ultimaConsultaComandosPendentesEm < INTERVALO_POLL_COMANDOS_HOSTINGER_MS) return;
  ultimaConsultaComandosPendentesEm = millis();

  String resposta;
  int status = requisicaoHttps("/comandos_pendentes.php", nullptr, true, &resposta);
  if (status != 200) {
    if (status > 0) {
      Serial.print("Hostinger: erro HTTP ");
      Serial.print(status);
      Serial.println(" em /comandos_pendentes.php");
    }
    return;
  }

  JsonDocument doc;
  DeserializationError erroJson = deserializeJson(doc, resposta);
  if (erroJson) {
    Serial.print("Hostinger: JSON invalido em comandos pendentes: ");
    Serial.println(erroJson.c_str());
    return;
  }

  if (!(doc["ok"] | false)) return;

  // Entrega cada comando ao loop() (núcleo 1), que é quem mexe nos relés.
  JsonArray comandos = doc["comandos"].as<JsonArray>();
  for (JsonObject c : comandos) {
    const char* tipo = c["tipo"] | "";
    const char* alvo = c["alvo"] | "";
    const char* valor = c["valor"] | "";
    if (!*tipo || !*alvo || !*valor) continue;
    ComandoRemoto cmd;
    strlcpy(cmd.tipo, tipo, sizeof(cmd.tipo));
    strlcpy(cmd.alvo, alvo, sizeof(cmd.alvo));
    strlcpy(cmd.valor, valor, sizeof(cmd.valor));
    // Espera até 1 s se a fila estiver cheia (o loop() esvazia a cada volta).
    if (xQueueSend(filaComandosRemotos, &cmd, pdMS_TO_TICKS(1000)) != pdTRUE) {
      Serial.println("Hostinger: fila de comandos remotos cheia, comando descartado");
    }
  }
}

// Eventos executados (local ou remoto) enviados à Hostinger.
void registrarEventoModo(const char* estadoModo, const char* origem) {
  enfileirarComandoHostinger("modo_cultivo", "modo_cultivo", estadoModo, origem);
}

void registrarEventoRele(int indiceRele, bool ligado, const char* origem) {
  enfileirarComandoHostinger("rele", nomeReleControle(indiceRele), ligado ? "ligado" : "desligado", origem);
}

void registrarEventoAcesso(const char* origem, const char* resultado) {
  enfileirarComandoHostinger("acesso", "Trava Acesso", resultado, origem);
}

// Confirma o horário de luz em uso; o dashboard compara com o pedido.
void registrarEventoFotoperiodo(ModoCultivo modo, const char* origem) {
  int inicio = (modo == VEGETACAO) ? inicioLuzVegetacaoMin : inicioLuzFloracaoMin;
  char hhmm[12];
  snprintf(hhmm, sizeof(hhmm), "%02d:%02d", (inicio / 60) % 24, inicio % 60);
  enfileirarComandoHostinger("fotoperiodo", modo == VEGETACAO ? "vegetativo" : "floracao", String(hhmm), origem);
}

void definirFotoperiodoRemoto(ModoCultivo modo, int inicioMin) {
  if (!inicioLuzValido(inicioMin)) return;
  int& alvo = (modo == VEGETACAO) ? inicioLuzVegetacaoMin : inicioLuzFloracaoMin;
  if (alvo != inicioMin) {
    alvo = inicioMin;
    salvarFotoperiodoNaMemoria();
    mostrarMensagemTemporaria(modo == VEGETACAO ? "Timer Veg salvo" : "Timer Flora salvo", 1500);
    atualizarOLED = true;
  }
  // Confirma mesmo se não mudou — o painel fica sabendo que o comando chegou.
  registrarEventoFotoperiodo(modo, "web");
}

// ---------------- SENSOR DE AR ----------------
// Só atualiza se variar >= 0.1°C ou 1%; pisca o indicador a cada leitura válida.
void atualizarDHT() {
  if (millis() - ultimoDHT < INTERVALO_DHT_MS) return;
  ultimoDHT = millis();

  float novaTemp = NAN;
  float novaUmid = NAN;

#if WOKWI_SIMULATION
  for (int tentativa = 0; tentativa < 3; tentativa++) {
    novaTemp = dht.readTemperature();
    novaUmid = dht.readHumidity();

    if (!isnan(novaTemp) && !isnan(novaUmid)) {
      break;
    }

    delay(20);
  }
#else
  if (sht40Disponivel) {
    sensors_event_t humidity, temp;
    memset(&humidity, 0, sizeof(humidity));
    memset(&temp, 0, sizeof(temp));

    if (sht4.getEvent(&humidity, &temp)) {
      novaTemp = temp.temperature;
      novaUmid = humidity.relative_humidity;
    } else {
      // Falha de CRC/timeout: mantém NAN.
      Serial.println("Falha na leitura do SHT40 (CRC/timeout)");
    }
  }
#endif

  // Sem leitura válida (falha de CRC/timeout, sensor desconectado ou não detectado ao ligar).
  if (isnan(novaTemp) || isnan(novaUmid)) {
    arFalhas++;
    if (arFalhas >= AR_FALHAS_PARA_INVALIDAR && (!isnan(tempAtual) || !isnan(umidAtual))) {
      tempAtual = NAN;
      umidAtual = NAN;
      atualizarOLED = true;
      Serial.println("Sensor de ar sem leitura - temperatura/umidade invalidadas (clima e aquecedor noturno desligam por seguranca)");
    }
#if !WOKWI_SIMULATION
    if (arFalhas % AR_FALHAS_PARA_REINICIAR_SENSOR == 0) {
      sht40Disponivel = sht4.begin();
      if (sht40Disponivel) {
        sht4.setPrecision(SHT4X_HIGH_PRECISION);
        sht4.setHeater(SHT4X_NO_HEATER);
      }
      Serial.println(sht40Disponivel ? "SHT40 reiniciado" : "SHT40 nao responde (verifique a fiacao I2C)");
    }
#endif
    return;
  }
  arFalhas = 0;

  if (!isnan(novaTemp) && (isnan(tempAtual) || fabs(tempAtual - novaTemp) >= 0.1f)) {
    tempAtual = novaTemp;
    atualizarOLED = true;
  }

  if (!isnan(novaUmid) && (isnan(umidAtual) || fabs(umidAtual - novaUmid) >= 1.0f)) {
    umidAtual = novaUmid;
    atualizarOLED = true;
  }

  // Indicador de sensor vivo, mesmo sem mudança de valor.
  if (!isnan(novaTemp) && !isnan(novaUmid)) {
    pulsoSensorAtivo = true;
    pulsoSensorAte = millis() + DURACAO_PULSO_SENSOR_MS;
    if (telaSelecionada == TELA_PRINCIPAL && estadoOLED == OLED_EXIBINDO) {
      atualizarOLED = true;
    }
  }
}

void atualizarPulsoSensor() {
  if (pulsoSensorAtivo && prazoVencido(pulsoSensorAte)) {
    pulsoSensorAtivo = false;
    if (telaSelecionada == TELA_PRINCIPAL && estadoOLED == OLED_EXIBINDO) {
      atualizarOLED = true;
    }
  }
}

// Sensor externo: mesma lógica do interno, com indicador próprio.
void atualizarDHTExterno() {
  if (millis() - ultimoDHTExterno < INTERVALO_DHT_EXTERNO_MS) return;
  ultimoDHTExterno = millis();

  float novaTemp = dhtExterno.readTemperature();
  float novaUmid = dhtExterno.readHumidity();
  bool mudou = false;

  if (!isnan(novaTemp) && (isnan(tempExterna) || fabs(tempExterna - novaTemp) >= 0.1f)) {
    tempExterna = novaTemp;
    mudou = true;
  }

  if (!isnan(novaUmid) && (isnan(umidExterna) || fabs(umidExterna - novaUmid) >= 1.0f)) {
    umidExterna = novaUmid;
    mudou = true;
  }

  if (mudou && telaSelecionada == TELA_PRINCIPAL && estadoOLED == OLED_EXIBINDO) {
    atualizarOLED = true;
  }

  if (!isnan(novaTemp) && !isnan(novaUmid)) {
    pulsoSensorExternoAtivo = true;
    pulsoSensorExternoAte = millis() + DURACAO_PULSO_SENSOR_MS;
    if (telaSelecionada == TELA_PRINCIPAL && estadoOLED == OLED_EXIBINDO) {
      atualizarOLED = true;
    }
  }
}

void atualizarPulsoSensorExterno() {
  if (pulsoSensorExternoAtivo && prazoVencido(pulsoSensorExternoAte)) {
    pulsoSensorExternoAtivo = false;
    if (telaSelecionada == TELA_PRINCIPAL && estadoOLED == OLED_EXIBINDO) {
      atualizarOLED = true;
    }
  }
}

// ---------------- SOLO (capacitivo v1.2) ----------------
void atualizarSolo() {
  if (millis() - ultimoSolo < INTERVALO_SOLO_MS) return;
  ultimoSolo = millis();

  // 16 leituras em mV; descarta as 4 maiores e as 4 menores (ruído do ADC e do oscilador do sensor).
  int amostras[SOLO_AMOSTRAS];
  for (int i = 0; i < SOLO_AMOSTRAS; i++) {
    amostras[i] = analogReadMilliVolts(SOIL_PIN);
    delayMicroseconds(200);
  }
  for (int i = 1; i < SOLO_AMOSTRAS; i++) {  // ordenação por inserção
    int v = amostras[i], j = i - 1;
    while (j >= 0 && amostras[j] > v) { amostras[j + 1] = amostras[j]; j--; }
    amostras[j + 1] = v;
  }
  long soma = 0;
  for (int i = 4; i < SOLO_AMOSTRAS - 4; i++) soma += amostras[i];
  int mv = soma / (SOLO_AMOSTRAS - 8);
  soloMv = mv;

  // Fora da faixa elétrica do sensor: solto, sem alimentação ou fio de sinal flutuando.
  bool foraDaFaixa = mv < SOLO_MV_MINIMO_VALIDO || mv > SOLO_MV_MAXIMO_VALIDO;
  if (foraDaFaixa) {
    if (++soloFalhas >= SOLO_FALHAS_PARA_INVALIDAR && soloValido) {
      soloValido = false;
      atualizarOLED = true;
      Serial.printf("Solo - sem leitura (%d mV fora de %d-%d)\n", mv, SOLO_MV_MINIMO_VALIDO, SOLO_MV_MAXIMO_VALIDO);
    }
    return;
  }
  soloFalhas = 0;

  // Invertido: mais mV = mais seco (0%), menos mV = mais úmido (100%).
  float fracao = (float)(SOLO_MV_SECO - mv) / (float)(SOLO_MV_SECO - SOLO_MV_UMIDO);
  int percentual = constrain((int)roundf(fracao * 100.0f), 0, 100);

  if (percentual != soloPercentual || !soloValido) {
    soloPercentual = percentual;
    soloValido = true;
    atualizarOLED = true;
    Serial.printf("Solo - mV: %d | Umidade: %d%%\n", soloMv, soloPercentual);
  }

  pulsoSensorSoloAtivo = true;
  pulsoSensorSoloAte = millis() + DURACAO_PULSO_SENSOR_MS;
  if (telaSelecionada == TELA_PRINCIPAL && estadoOLED == OLED_EXIBINDO) {
    atualizarOLED = true;
  }
}

// ---------------- CAIXA D'ÁGUA (RCWL-1655, modo GPIO compatível com HC-SR04) ----------------
// Uma medição: pulso de 20 µs no TRIG (o RCWL pede no mínimo 10 µs) e tempo do eco no ECHO. Compensa a velocidade do som
// pela temperatura (331,3 + 0,606·T m/s). NAN se não houver eco.
float medirDistanciaAguaCm() {
  digitalWrite(AGUA_TRIG_PIN, LOW);
  delayMicroseconds(3);
  digitalWrite(AGUA_TRIG_PIN, HIGH);
  delayMicroseconds(20);
  digitalWrite(AGUA_TRIG_PIN, LOW);
  unsigned long duracao = pulseIn(AGUA_ECHO_PIN, HIGH, AGUA_TIMEOUT_US);
  if (duracao == 0) return NAN;
  float temp = isnan(tempExterna) ? (isnan(tempAtual) ? 20.0f : tempAtual) : tempExterna;
  float somMs = 331.3f + 0.606f * temp;
  return duracao * somMs / 20000.0f;  // µs * m/s -> cm, dividido por 2 (ida e volta)
}

// Não bloqueante: 5 medições espaçadas de 100 ms a cada 10 s, depois a mediana vira nível, litros e %.
void atualizarNivelAgua() {
  if (pingsAguaFeitos == 0 && ultimoCicloAguaEm != 0 && millis() - ultimoCicloAguaEm < INTERVALO_AGUA_MS) return;
  if (pingsAguaFeitos > 0 && millis() - ultimoPingAguaEm < AGUA_ENTRE_PINGS_MS) return;
  if (pingsAguaFeitos == 0) ultimoCicloAguaEm = millis();
  ultimoPingAguaEm = millis();
  pingsAgua[pingsAguaFeitos++] = medirDistanciaAguaCm();
  if (pingsAguaFeitos < AGUA_PINGS) return;
  pingsAguaFeitos = 0;

  // Só medições plausíveis: fora da zona cega e no máximo 20 cm além do fundo.
  float validas[AGUA_PINGS];
  int n = 0, naZonaCega = 0, semEco = 0, longeDemais = 0;
  for (int i = 0; i < AGUA_PINGS; i++) {
    float d = pingsAgua[i];
    if (isnan(d)) semEco++;
    else if (d < AGUA_DISTANCIA_MINIMA_CM) naZonaCega++;
    else if (d <= AGUA_DISTANCIA_MAXIMA_CM) validas[n++] = d;
    else longeDemais++;
  }
#if AGUA_DIAGNOSTICO
  Serial.print("Agua bruto (cm):");
  for (int i = 0; i < AGUA_PINGS; i++) {
    if (isnan(pingsAgua[i])) Serial.print(" ---");
    else Serial.printf(" %.1f", pingsAgua[i]);
  }
  Serial.printf(" | validas %d, sem eco %d, zona cega (<%.0f) %d, longe (>%.0f) %d\n",
                n, semEco, AGUA_DISTANCIA_MINIMA_CM, naZonaCega, AGUA_DISTANCIA_MAXIMA_CM, longeDemais);
#endif
  // Distância bruta: mediana de todos os ecos, mesmo fora da faixa da caixa. Vai para o painel
  // (agua_distancia_cm) para conferir com a trena; litros e % só saem das medições válidas.
  float ecos[AGUA_PINGS];
  int nEcos = 0;
  for (int i = 0; i < AGUA_PINGS; i++) if (!isnan(pingsAgua[i])) ecos[nEcos++] = pingsAgua[i];
  for (int i = 1; i < nEcos; i++) {
    float v = ecos[i];
    int j = i - 1;
    while (j >= 0 && ecos[j] > v) { ecos[j + 1] = ecos[j]; j--; }
    ecos[j + 1] = v;
  }
  float distanciaBruta = nEcos >= 3 ? ecos[nEcos / 2] : NAN;

  if (n < 3) {
    if (isnan(aguaDistanciaCm) != isnan(distanciaBruta) || (!isnan(distanciaBruta) && fabs(aguaDistanciaCm - distanciaBruta) >= 0.5f)) {
      atualizarOLED = true;
    }
    aguaDistanciaCm = distanciaBruta;
    aguaFalhas++;
    // Avisa ao chegar no limite, mesmo que nunca tenha havido leitura válida desde o boot.
    if (aguaFalhas == AGUA_FALHAS_PARA_INVALIDAR) {
      aguaNivelCm = aguaLitros = aguaPercentual = NAN;
      atualizarOLED = true;
      if (semEco >= 3) {
        Serial.println("Caixa d'agua - RCWL-1655 sem eco: confira VCC 3V3, GND, TRIG->GPIO12, ECHO->GPIO13 e se TRIG/ECHO nao estao trocados");
      } else if (naZonaCega >= 3) {
        Serial.printf("Caixa d'agua - eco a menos de %.0f cm: agua na zona cega (caixa acima de ~%.0f L) ou som batendo na tampa/borda do furo\n",
                      AGUA_DISTANCIA_MINIMA_CM, (AGUA_SENSOR_ATE_FUNDO_CM - AGUA_DISTANCIA_MINIMA_CM) * AGUA_LITROS_POR_CM);
      } else if (longeDemais >= 3) {
        Serial.printf("Caixa d'agua - distancia maior que %.0f cm: sensor mirando fora da caixa ou AGUA_SENSOR_ATE_FUNDO_CM errado\n", AGUA_DISTANCIA_MAXIMA_CM);
      } else {
        Serial.println("Caixa d'agua - leituras instaveis do RCWL-1655 (eco na parede ou no furo da tampa?)");
      }
    }
    return;
  }
  aguaFalhas = 0;
  for (int i = 1; i < n; i++) {  // mediana
    float v = validas[i];
    int j = i - 1;
    while (j >= 0 && validas[j] > v) { validas[j + 1] = validas[j]; j--; }
    validas[j + 1] = v;
  }
  float distancia = validas[n / 2];
  float nivel = constrain(AGUA_SENSOR_ATE_FUNDO_CM - distancia, 0.0f, CAIXA_ALTURA_CM);
  float litros = AGUA_LITROS_POR_CM * nivel;
  float percentual = constrain(litros / CAIXA_CAPACIDADE_L * 100.0f, 0.0f, 100.0f);

  bool mudou = isnan(aguaLitros) || fabs(aguaLitros - litros) >= 0.5f;
  aguaDistanciaCm = distancia;
  aguaNivelCm = nivel;
  aguaLitros = litros;
  aguaPercentual = percentual;
  if (mudou) {
    atualizarOLED = true;
    Serial.printf("Caixa d'agua - distancia %.1f cm | nivel %.1f cm | %.1f L (%.0f%%)\n", distancia, nivel, litros, percentual);
  }

  // Proteção da bomba: caixa abaixo de 10% desliga a irrigação na hora.
  if (irrigacaoBloqueadaPelaAgua() && estadoReles[RELE_IRRIGACAO]) {
    acionarRele(RELE_IRRIGACAO, false);
    registrarEventoRele(RELE_IRRIGACAO, false, "protecao_agua");
    salvarEstadoNaMemoria();
    Serial.println("Irrigacao desligada: caixa d'agua abaixo de 10% (protecao da bomba)");
  }
}

void atualizarPulsoSensorSolo() {
  if (pulsoSensorSoloAtivo && prazoVencido(pulsoSensorSoloAte)) {
    pulsoSensorSoloAtivo = false;
    if (telaSelecionada == TELA_PRINCIPAL && estadoOLED == OLED_EXIBINDO) {
      atualizarOLED = true;
    }
  }
}

// ---------------- FOTOPERÍODO ----------------
void janelaLuzAtual(int& inicio, int& fim) {
  if (modoAtual == VEGETACAO) {
    inicio = inicioLuzVegetacaoMin;
    fim = (inicioLuzVegetacaoMin + DURACAO_LUZ_VEGETACAO_MIN) % (24 * 60);
  } else {
    inicio = inicioLuzFloracaoMin;
    fim = (inicioLuzFloracaoMin + DURACAO_LUZ_FLORACAO_MIN) % (24 * 60);
  }
}

bool luzDeveEstarLigada(const DateTime& now) {
  int minutosAgora = now.hour() * 60 + now.minute();
  int inicio, fim;
  janelaLuzAtual(inicio, fim);

  if (inicio < fim) {
    return minutosAgora >= inicio && minutosAgora < fim;
  }
  return minutosAgora >= inicio || minutosAgora < fim;
}

const unsigned long ESPERA_HORA_LUZ_MS = 10UL * 60UL * 1000UL;

// Override manual sobrepõe o resultado, mas o timer continua sendo calculado.
void controlarLuz(const DateTime& now) {
  if (modoControleLuz != LUZ_AUTOMATICA && overrideLuzAte != 0 && prazoVencido(overrideLuzAte)) {
    modoControleLuz = LUZ_AUTOMATICA;
    overrideLuzAte = 0;
    atualizarOLED = true;
  }

  bool estadoAnterior = estadoReles[RELE_LUZ];

  // RTC parou (sem bateria) e o NTP ainda não respondeu: a hora é a da compilação, não a real.
  // Mantém a luz como estava antes de desligar por até 10 min, esperando a hora certa.
  bool estadoAutomatico = (!horaConfiavel() && millis() < ESPERA_HORA_LUZ_MS)
    ? estadoAnterior : luzDeveEstarLigada(now);
  bool novoEstado;

  switch (modoControleLuz) {
    case LUZ_MANUAL_LIGADA:
      novoEstado = true;
      break;
    case LUZ_MANUAL_DESLIGADA:
      novoEstado = false;
      break;
    case LUZ_AUTOMATICA:
    default:
      novoEstado = estadoAutomatico;
      break;
  }

  acionarRele(RELE_LUZ, novoEstado);
  if (estadoAnterior != novoEstado) salvarLuz(novoEstado);

  // Na primeira passada depois de ligar, informa o estado da luz mesmo sem mudança.
  static bool luzInformadaAposBoot = false;
  if (estadoAnterior != novoEstado || !luzInformadaAposBoot) {
    registrarEventoRele(RELE_LUZ, novoEstado, modoControleLuz == LUZ_AUTOMATICA ? "automatico_luz" : "override_manual_luz");
    luzInformadaAposBoot = true;
    atualizarOLED = true;
  }
}

// ---------------- LUZ PARA A CÂMERA (ESP-NOW, firmware 2.17.0) ----------------
// Avisa a câmera (esp32cam/) direto pelo rádio, sem passar pelo site: estado real do relé da luz e
// horários da fase atual. É um aviso aberto (broadcast), sem parear. As duas placas precisam estar no
// mesmo Wi-Fi. Mudou aqui, mude igual em esp32cam/src/main.cpp.
struct __attribute__((packed)) PacoteLuz {
  uint32_t marca;      // LUZ_RADIO_MARCA
  uint8_t versao;      // LUZ_RADIO_VERSAO
  uint8_t luz;         // relé da luz agora: 1 ligado, 0 desligado
  uint16_t acendeMin;  // horário da fase atual, em minutos desde a meia-noite
  uint16_t apagaMin;
  uint32_t rede;       // resumo do nome do Wi-Fi: ignora outra estufa por perto, em outra rede
};
static_assert(sizeof(PacoteLuz) == 14, "PacoteLuz precisa ser igual nos dois firmwares");
const uint32_t LUZ_RADIO_MARCA = 0x5A554C43;  // "CLUZ"
const uint8_t LUZ_RADIO_VERSAO = 1;

uint32_t resumoDaRede(const char* ssid) {  // FNV-1a
  uint32_t h = 2166136261UL;
  for (; *ssid; ssid++) h = (h ^ (uint8_t)*ssid) * 16777619UL;
  return h;
}

const uint8_t LUZ_RADIO_DESTINO[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
const unsigned long LUZ_RADIO_INTERVALO_MS = 2000;
const unsigned long LUZ_RADIO_REPETICAO_MS = 100;  // quando a luz troca: avisos seguidos
const int LUZ_RADIO_REPETICOES = 4;                // broadcast não tem confirmação, então repete

bool iniciarRadioLuz() {
  esp_now_deinit();  // depois que o Wi-Fi reinicia o rádio, começa do zero
  if (esp_now_init() != ESP_OK) return false;
  esp_now_peer_info_t destino = {};
  memcpy(destino.peer_addr, LUZ_RADIO_DESTINO, 6);
  destino.channel = 0;  // o canal em uso pelo Wi-Fi
  destino.ifidx = WIFI_IF_STA;
  destino.encrypt = false;
  return esp_now_add_peer(&destino) == ESP_OK;
}

void atualizarRadioLuz() {
  static bool pronto = false;
  static bool wifiAntes = false;
  static bool falhou = false;
  static int luzAvisada = -1;
  static int repeticoes = 0;
  static unsigned long ultimoAviso = 0;

  if (wifiConectado && !wifiAntes) pronto = false;  // reconectou: o rádio pode ter sido reiniciado
  wifiAntes = wifiConectado;

  int luz = estadoReles[RELE_LUZ] ? 1 : 0;
  if (luz != luzAvisada) {
    luzAvisada = luz;
    repeticoes = LUZ_RADIO_REPETICOES;
  }
  if (millis() - ultimoAviso < (repeticoes > 0 ? LUZ_RADIO_REPETICAO_MS : LUZ_RADIO_INTERVALO_MS)) return;
  ultimoAviso = millis();
  if (repeticoes > 0) repeticoes--;

  if (!pronto) pronto = iniciarRadioLuz();
  if (pronto) {
    int inicio, fim;
    janelaLuzAtual(inicio, fim);
    PacoteLuz p = {};
    p.marca = LUZ_RADIO_MARCA;
    p.versao = LUZ_RADIO_VERSAO;
    p.luz = (uint8_t)luz;
    p.acendeMin = (uint16_t)inicio;
    p.apagaMin = (uint16_t)fim;
    p.rede = resumoDaRede(cfgSsid.c_str());
    pronto = esp_now_send(LUZ_RADIO_DESTINO, (const uint8_t*)&p, sizeof(p)) == ESP_OK;
  }
  if (falhou == pronto) {  // avisa só quando muda
    falhou = !pronto;
    Serial.println(falhou ? "Camera: falha no aviso da luz por radio" : "Camera: aviso da luz por radio ok");
  }
}

// Tempo até a luz trocar de estado ("HHhMMm"), tratando a virada da meia-noite.
String tempoRestante(const DateTime& now) {
  int minutosAgora = now.hour() * 60 + now.minute();

  int inicio;
  int fim;
  janelaLuzAtual(inicio, fim);

  bool ligado;
  int minutosRestantes;

  if (inicio < fim) {
    ligado = (minutosAgora >= inicio && minutosAgora < fim);

    if (ligado) {
      minutosRestantes = fim - minutosAgora;
    } else {
      if (minutosAgora < inicio) {
        minutosRestantes = inicio - minutosAgora;
      } else {
        minutosRestantes = (24 * 60 - minutosAgora) + inicio;
      }
    }
  } else {
    ligado = (minutosAgora >= inicio || minutosAgora < fim);

    if (ligado) {
      if (minutosAgora >= inicio) {
        minutosRestantes = (24 * 60 - minutosAgora) + fim;
      } else {
        minutosRestantes = fim - minutosAgora;
      }
    } else {
      minutosRestantes = inicio - minutosAgora;
    }
  }

  int horas = minutosRestantes / 60;
  int minutos = minutosRestantes % 60;

  char buffer[10];
  snprintf(buffer, sizeof(buffer), "%02dh%02dm", horas, minutos);
  return String(buffer);
}

// Tempo até o override manual expirar ("HHhMMm").
String tempoRestanteOverrideLuz() {
  unsigned long restanteMs = msAtePrazo(overrideLuzAte);
  unsigned long minutosRestantes = restanteMs / 60000UL;

  int horas = minutosRestantes / 60;
  int minutos = minutosRestantes % 60;

  char buffer[10];
  snprintf(buffer, sizeof(buffer), "%02dh%02dm", horas, minutos);
  return String(buffer);
}

// Botão físico que libera a trava.
void atualizarBotaoAcesso() {
  static bool ultimoEstadoLido = HIGH;
  static bool estadoEstavel = HIGH;
  static unsigned long debounce = 0;
  static bool acionamentoProcessado = false;

  bool leitura = digitalRead(BOTAO_TRV_PIN);

  if (leitura != ultimoEstadoLido) {
    debounce = millis();
    ultimoEstadoLido = leitura;
  }

  if ((millis() - debounce) < DEBOUNCE_BOTAO_MS) {
    return;
  }

  if (leitura != estadoEstavel) {
    estadoEstavel = leitura;

    if (estadoEstavel == HIGH) {
      acionamentoProcessado = false;
    }
  }

  if (estadoEstavel == LOW && !acionamentoProcessado) {
      acionamentoProcessado = true;

      liberarAcessoPor(3000);
      beep(150);
      mostrarMensagemTemporaria("Porta Liberada", 1500);
      registrarEventoAcesso("botao", "liberado");
  }
}

// Envia a leitura à Hostinger a cada INTERVALO_ENVIO_LEITURA_HOSTINGER_MS.
void atualizarEnvioLeituraHostinger() {
  if (millis() - ultimoEnvioLeituraHostingerEm < INTERVALO_ENVIO_LEITURA_HOSTINGER_MS) return;

  ultimoEnvioLeituraHostingerEm = millis();
  enviarLeituraHostinger();
}

// ---------------- SETUP ----------------
// Recuperação do barramento I2C: um dispositivo sem alimentação pode prender
// SDA em LOW e travar o OLED. Pulsa SCL até soltar e força um STOP.
void recuperarBarramentoI2C() {
  pinMode(SDA_PIN, INPUT_PULLUP);
  pinMode(SCL_PIN, OUTPUT);
  digitalWrite(SCL_PIN, HIGH);

  // Até 9 pulsos de clock.
  for (int i = 0; i < 9; i++) {
    if (digitalRead(SDA_PIN) == HIGH) break;
    digitalWrite(SCL_PIN, LOW);
    delayMicroseconds(5);
    digitalWrite(SCL_PIN, HIGH);
    delayMicroseconds(5);
  }

  // STOP manual.
  pinMode(SDA_PIN, OUTPUT);
  digitalWrite(SDA_PIN, LOW);
  delayMicroseconds(5);
  digitalWrite(SCL_PIN, HIGH);
  delayMicroseconds(5);
  digitalWrite(SDA_PIN, HIGH);
  delayMicroseconds(5);
}

// Mensagem de boot (antes do sistema de telas).
void mensagemInicializacao(const String& linha1, const String& linha2) {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 20);
  display.print(linha1);
  if (linha2.length() > 0) {
    display.setCursor(0, 34);
    display.print(linha2);
  }
  display.display();
}

// Ordem: relés desligados -> entradas -> I2C -> OLED/sensores -> RTC ->
// NVRAM -> WiFi/NTP.
void setup() {
  Serial.begin(115200);
  mtxRede = xSemaphoreCreateMutex(); // antes de qualquer registrarEvento...()

  pinMode(BUZZER, OUTPUT);
  digitalWrite(BUZZER, LOW);

  // Relés começam desligados, menos a luz, que começa como estava antes de desligar
  // (a flash guarda isso). O nível é escrito antes do pinMode para não dar pulso no relé.
  bool luzAntes = lerLuzSalva();
  for (int i = 0; i < TOTAL_RELES; i++) {
    bool liga = (i == RELE_LUZ) && luzAntes;
    int nivel = liga == RELE_ATIVO_EM_BAIXO ? LOW : HIGH;
    digitalWrite(reles[i], nivel);
    pinMode(reles[i], OUTPUT);
    digitalWrite(reles[i], nivel);
    estadoReles[i] = liga;
  }

  pinMode(SOIL_PIN, INPUT);
  analogSetPinAttenuation(SOIL_PIN, ADC_11db);  // faixa de ~0 a 3,1 V (saída do sensor capacitivo)
  pinMode(AGUA_TRIG_PIN, OUTPUT);
  digitalWrite(AGUA_TRIG_PIN, LOW);
  pinMode(AGUA_ECHO_PIN, INPUT);
  pinMode(BOTAO_OLED_PIN, INPUT_PULLUP);
  pinMode(BOTAO_TRV_PIN, INPUT_PULLUP);
  ultimoEstadoBotao = digitalRead(BOTAO_OLED_PIN);
  estadoEstavelBotaoOLED = ultimoEstadoBotao;

  pixel.begin();
  pixel.show();

  recuperarBarramentoI2C(); // antes do Wire.begin()
  Wire.begin(SDA_PIN, SCL_PIN);

  bool displayOk = false;
  for (int tentativa = 0; tentativa < 3 && !displayOk; tentativa++) {
    displayOk = display.begin(SSD1306_SWITCHCAPVCC, SCREEN_ADDRESS);
    if (!displayOk) delay(50);
  }
  if (!displayOk) {
    Serial.println("Falha ao iniciar o display OLED (mesmo apos tentativas)");
  }
  display.setRotation(0);
  mensagemInicializacao("Iniciando...");

#if WOKWI_SIMULATION
  dht.begin();
#else
  sht40Disponivel = sht4.begin();
  if (sht40Disponivel) {
    sht4.setPrecision(SHT4X_HIGH_PRECISION);
    sht4.setHeater(SHT4X_NO_HEATER);
  }
#endif
  dhtExterno.begin(); // sensor externo

  rtcDisponivel = rtc.begin();
  Serial.print("RTC detectado: ");
  Serial.println(rtcDisponivel ? "sim" : "NAO - verifique fiacao SDA/SCL");

  if (rtcDisponivel && !rtc.isrunning()) {
    // Oscilador parado (sem bateria): parte da hora de compilação até o NTP.
    Serial.println("RTC parado (sem bateria?). Ajustando para hora de compilacao... "
                   "Troque a bateria do modulo do relogio.");
    rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));
    rtcPerdeuHora = true;
  }

  restaurarEstadoDaMemoria();
  restaurarFotoperiodoDaMemoria();
  restaurarDuracaoLuzDaMemoria();
  // Garante a cópia na flash (no 1º boot depois de atualizar ela ainda não existe).
  salvarEstadoNaMemoria();
  salvarFotoperiodoNaMemoria();
  salvarDuracaoLuzNaMemoria();
  // Decide a luz já, sem esperar Wi-Fi e NTP (antes ela ficava apagada até ~25 s).
  controlarLuz(obterAgora());
  restaurarClima();
  restaurarAquecedorNoturno();
  restaurarCaixaAuto();
  // Informa ao dashboard a fase e os horários de luz em uso. Se a memória do relógio tiver
  // zerado (bateria do RTC fraca ou ausente), o servidor vê a diferença e reenvia o que
  // está salvo no painel.
  registrarEventoModo(modoAtual == FLORACAO ? "floracao" : "vegetativo", "boot");
  registrarEventoFotoperiodo(VEGETACAO, "boot");
  registrarEventoFotoperiodo(FLORACAO, "boot");
  registrarEventoDuracaoLuz("boot");
  registrarEventoClima("boot");
  registrarEventoAquecedorNoturno("boot");
  registrarEventoCaixaAuto("boot");
  conferirOtaAoLigar();            // depois de uma atualização remota: ficou a versão nova ou voltou a anterior?
  registrarEstadoInicialReles();   // estado real dos relés depois do reinício

  carregarConfigRede();
#if !WOKWI_SIMULATION
  if (!redeConfigurada() || botaoPortalPressionado()) {
    abrirPortalConfiguracao();
  }
#endif

  mensagemInicializacao("Conectando WiFi");
  ultimaTentativaWiFi = millis();
  wifiConectado = conectarWiFi();
  Serial.println(wifiConectado ? "WiFi conectado" : "Falha ao conectar WiFi");

  if (wifiConectado) {
    mensagemInicializacao("Sincronizando", "hora via NTP");
    horaSincronizada = sincronizarHoraNTP();
  }

  if (wifiConectado && horaSincronizada) {
    mensagemInicializacao("Sistema OK", "Hora sincronizada");
  } else if (rtcDisponivel) {
    mensagemInicializacao("Sistema OK", "Usando RTC local");
  } else {
    mensagemInicializacao("Sem RTC/WiFi", "Hora limitada");
  }

  beep(300);
  delay(1200);

  if (wifiConectado) {
    Serial.print("WiFi conectado, IP: ");
    Serial.println(WiFi.localIP());
    mensagemInicializacao("IP:", WiFi.localIP().toString());
    delay(1800);
  }

  estadoOLED = OLED_DESCANSO;
  atualizarOLED = true;
  renderizarOLED(obterAgora());

  // A partir daqui toda a comunicação com o painel roda no núcleo 0.
  iniciarVigiaRede();
  iniciarTarefaRede();

  // Watchdog do loop(): ligado só depois do setup (o portal de configuração pode demorar).
  esp_task_wdt_init(WATCHDOG_LOOP_S, true); // reconfigura o watchdog que já existe
  esp_task_wdt_add(NULL);                   // NULL = esta tarefa (a do setup/loop)
}

// ---------------- LOOP ----------------
// Tudo não bloqueante; cada atualizarX() controla o próprio intervalo.
void loop() {
  esp_task_wdt_reset();         // "estou vivo" para o watchdog do loop
  atualizarLEDVPD();            // cor do NeoPixel reflete a zona do VPD atual
  atualizarBuzzer();           // desliga o beep quando o tempo expira
  atualizarAcesso();           // fecha a trava quando o tempo expira
  atualizarMensagemTemporaria(); // fecha mensagens temporárias do OLED
  mostrarProgressoOta();       // andamento da atualização remota no OLED
  atualizarBotaoOLED();        // lê o botão de navegação (debounce + clique curto/longo)
  atualizarBotaoAcesso();      // lê o botão físico de liberar acesso
  atualizarTimeoutOLED();      // volta pra tela de descanso por inatividade
  atualizarDHT();              // lê temperatura/umidade do ar (a cada 2s)
  atualizarDHTExterno();       // lê temperatura/umidade externas (fora da estufa)
  atualizarPulsoSensor();      // apaga o indicador de "sensor vivo" (interno)
  atualizarPulsoSensorExterno(); // apaga o indicador de "sensor vivo" (externo)
  atualizarSolo();             // lê umidade do solo (a cada 1s, com média)
  atualizarNivelAgua();        // caixa d'água pelo RCWL-1655 (a cada 10s, mediana de 5)
  atualizarEnchimentoCaixa();  // abre a entrada de água no mínimo e fecha no máximo (com travas)
  atualizarPulsoSensorSolo();  // apaga o indicador de "sensor vivo" (solo)
  atualizarSincronizacaoHora(); // tenta NTP periodicamente até sincronizar
  atualizarConexaoWiFi();      // reconecta WiFi com backoff se cair
  // A rede roda na tarefaRede (núcleo 0). Aqui só se entrega e recebe dados dela:
  atualizarEnvioLeituraHostinger(); // monta a leitura a cada 20 s para o banco
  atualizarEstadoHostinger();  // estado ao vivo para a Hostinger a cada 5 s
  processarComandosRemotos();  // aplica os comandos do painel recebidos pela rede
  mostrarMensagemDaRede();     // mensagens da rede no OLED (ex.: "Vinculado!")
  atualizarVigiaRede();        // Wi-Fi conectado mas sem servidor: reconecta e, se preciso, reinicia

  // Mantém relógio/temporizadores visíveis atualizados mesmo sem mudança de sensor
  if (estadoOLED != OLED_DESCANSO && millis() - ultimoRefreshPeriodicoOLED >= INTERVALO_REFRESH_PERIODICO_MS) {
    ultimoRefreshPeriodicoOLED = millis();
    atualizarOLED = true;
  }

  // Anima a tela de descanso (sol/lua) em quadros curtos
  if (estadoOLED == OLED_DESCANSO && millis() - ultimoFrameAnimacaoDescanso >= INTERVALO_ANIMACAO_DESCANSO_MS) {
    ultimoFrameAnimacaoDescanso = millis();
    atualizarOLED = true;
  }

  DateTime now = obterAgora(); // uma única leitura de "agora" para o resto do ciclo

  controlarLuz(now);   // aplica fotoperíodo/override no relé de luz
  atualizarRadioLuz(); // avisa a câmera pelo rádio (ESP-NOW)
  atualizarClima();    // umidificador pelo VPD da fase escolhida + aquecedor noturno
  renderizarOLED(now);  // só efetivamente desenha se atualizarOLED == true
}
