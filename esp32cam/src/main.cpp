// CULTIVO — câmera ESP32-S3 N16R8 com OV5640 (firmware 1.5.0)
//
// Três fluxos:
//   - AO VIVO: fotos XGA (1024x768) enviadas ao site (camera_enviar.php). Com alguém olhando a
//     página Início, uma atrás da outra (vídeo); sem ninguém, uma a cada 3 s.
//   - CARTÃO SD: a cada INTERVALO_CARTAO_MIN minutos (hora certa, fuso de Brasília), foto em 5 MP salva em
//     /AAAA-MM-DD/HHMM.jpg. A primeira foto sai logo ao ligar.
//   - FOTOS PELO SITE: a resposta de cada envio pode trazer um pedido (lista ou foto do cartão), que é
//     lido e devolvido em cartao_enviar.php. Só leitura.
// Visão noturna: o controlador informa se a luz está acesa. Três fontes, nesta ordem:
//   1. RÁDIO: estado real do relé, direto do controlador (ESP-NOW), sem internet.
//   2. SITE: o mesmo estado, na resposta de cada envio.
//   3. HORÁRIOS de acender e apagar, guardados na flash, se as duas anteriores se calarem.
// Com a luz apagada, o filtro IR-cut sai (ponte H)
// e a imagem vira P&B. O iluminador IR 940 nm tem sensor próprio e liga sozinho no escuro.

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_idf_version.h>
#include <Preferences.h>
#include <esp_task_wdt.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <SD_MMC.h>
#include <time.h>
#include "esp_camera.h"
#include "secrets.h"  // copie include/secrets.example.h para include/secrets.h e preencha

#define CAMERA_VERSAO "1.5.0"

// ===================== PINOS DA CÂMERA (CONFIRA COM A SUA PLACA) =====================
// Mapa da família ESP32-S3 CAM N16R8 com conector DVP de 24 pinos (OV5640).
// Se a câmera não iniciar (log "falha ao iniciar câmera"), confira na serigrafia da placa.
#define CAM_PWDN   -1
#define CAM_RESET  -1
#define CAM_XCLK   15
#define CAM_SIOD    4
#define CAM_SIOC    5
#define CAM_D0     11
#define CAM_D1      9
#define CAM_D2      8
#define CAM_D3     10
#define CAM_D4     12
#define CAM_D5     18
#define CAM_D6     17
#define CAM_D7     16
#define CAM_VSYNC   6
#define CAM_HREF    7
#define CAM_PCLK   13

// ===================== CARTÃO MICROSD (modo SDMMC de 1 bit) =====================
const int SD_PINO_CMD = 38;
const int SD_PINO_CLK = 39;
const int SD_PINO_D0  = 40;

// ===================== FILTRO IR-CUT =====================
// Ponte H do filtro IR-cut (interruptor de 2 fios do módulo). Usa GPIO 41 e 42,
// porque 39 e 40 são do cartão SD. PINO_IRCUT_A = -1 desliga o controle (noite fica em P&B).
const int PINO_IRCUT_A = 41;
const int PINO_IRCUT_B = 42;
const uint32_t IRCUT_PULSO_MS = 100;  // pulso curto: a bobina não pode ficar ligada direto

// ===================== RESOLUÇÕES E QUALIDADE =====================
const framesize_t TAMANHO_CARTAO  = FRAMESIZE_QSXGA;  // 2592 x 1944 (5 MP), para o cartão
const framesize_t TAMANHO_AO_VIVO = FRAMESIZE_XGA;    // 1024 x 768, para o site
const int QUALIDADE_JPEG = 12;  // igual ao teste; número menor = mais qualidade e arquivo maior

// Orientação da imagem. IMAGEM_INVERTIDA = câmera de cabeça para baixo (flip vertical).
// IMAGEM_ESPELHADA = espelho horizontal (só se a imagem ficar trocada da esquerda para a direita).
const bool IMAGEM_INVERTIDA = true;
const bool IMAGEM_ESPELHADA = false;

// ===================== TEMPOS, LIMITES E FUSO =====================
const uint32_t INTERVALO_AO_VIVO_MS = 3000;   // ninguém assistindo: uma foto a cada 3 s
const uint32_t INTERVALO_ASSISTINDO_MS = 250; // alguém assistindo: no máximo 4 fotos por segundo
const uint32_t INTERVALO_CARTAO_MIN = 30;     // uma foto a cada 30 min no cartão
const uint32_t TIMEOUT_ENVIO_MS = 8000;       // espera pela resposta do site
const uint32_t TIMEOUT_CONEXAO_MS = 5000;     // abrir a conexão
const uint32_t TIMEOUT_TLS_S = 8;             // negociar o HTTPS
const int FALHAS_CAPTURA_ATE_REINICIAR = 2;   // cada falha já espera uns 4 s pela câmera

// Vigia: age pelo TEMPO sem resposta do site, não pelo número de falhas (cada falha pode levar de 1 a 40 s).
const uint32_t VIGIA_RADIO_MS = 40000;            // religa o Wi-Fi
const uint32_t VIGIA_RADIO_REPETIR_MS = 300000;   // e de novo a cada 5 min, se não adiantar
const uint32_t VIGIA_REINICIAR_MS = 150000;       // reinicia a placa
const uint32_t VIGIA_REINICIAR_ESPACADO_MS = 1800000;  // depois de 3 reinícios sem resultado: a cada 30 min
const uint32_t REINICIOS_ANTES_DE_ESPACAR = 3;
const uint32_t WATCHDOG_S = 180;                  // programa travado de vez: o chip reinicia sozinho
const uint32_t RESUMO_MS = 60000;                 // linha "Rede:" no monitor serial
const uint64_t CARTAO_MIN_LIVRE_MB = 300;     // abaixo disso, apaga as fotos do dia mais antigo
const uint64_t CARTAO_RESERVA_MB = 20;        // abaixo disso, mesmo depois da limpeza, não grava
const size_t FOTO_SITE_MAX = 2 * 1024 * 1024;  // mesmo limite do site (CAMERA_TAMANHO_MAX)
const long FUSO_SEGUNDOS = -3L * 3600L;       // Brasília (UTC-3)

// Validade de cada fonte do estado da luz. Passou disso sem notícia, usa a próxima.
const uint32_t LUZ_RADIO_VALIDADE_MS = 15000;  // o controlador avisa a cada 2 s
const uint32_t LUZ_RADIO_RECENTE_MS = 6000;    // rádio falhando: volta a pedir o estado ao site antes de precisar dele
const uint32_t LUZ_SITE_VALIDADE_MS = 30000;   // conta desde que o controlador informou o site

// Limite do ganho automático (vezes). Mais ganho clareia no escuro, mas aumenta o ruído.
const int GANHO_MAX_DIA = 8;
const int GANHO_MAX_NOITE = 32;

// ===================== ESTADO =====================
bool noite = false;
int falhasCaptura = 0;
bool envioOk = false;      // último envio ao site deu certo (para avisar só quando muda)
bool assistindo = false;   // o site respondeu que há alguém na página Início
String pedidoCartao = "";  // pedido do site para o cartão, vindo na última resposta
bool ntpIniciado = false;
bool cartaoOk = false;
long ultimoBlocoGravado = -1;  // bloco de INTERVALO_CARTAO_MIN minutos já gravado no cartão

// ===================== QUEDAS DA TRANSMISSÃO =====================
// O motivo da última queda fica na memória do RTC, que sobrevive ao reinício (não à falta de energia), e vai
// ao site na primeira foto que passar. O painel mostra em Dispositivo -> Atividade recente.
enum Causa : uint8_t { CAUSA_NENHUMA, CAUSA_WIFI, CAUSA_REDE, CAUSA_HTTP, CAUSA_CAPTURA, CAUSA_ENERGIA, CAUSA_TENSAO, CAUSA_TRAVOU, CAUSA_ERRO, TOTAL_CAUSAS };
const char* const NOME_CAUSA[TOTAL_CAUSAS] = {"nenhuma", "wifi", "rede", "http", "captura", "energia", "tensao", "travou", "erro"};

struct Queda {
  uint32_t marca;
  uint32_t reinicios;  // reinícios automáticos seguidos, sem uma foto entregue entre eles
  int32_t codigo;      // HTTP, ou erro negativo do HTTPClient
  int32_t rssi;        // sinal do Wi-Fi na falha (0 = desconectado)
  uint8_t causa;
  uint8_t reiniciou;
};
const uint32_t QUEDA_MARCA = 0x51554544;
RTC_NOINIT_ATTR Queda queda;

uint32_t ultimoContatoEm = 0;  // última resposta do site, qualquer que seja o código HTTP
uint32_t ultimoRadioEm = 0;
bool radioReligado = false;

void alimentarWatchdog() { esp_task_wdt_reset(); }

// Guarda a primeira causa; perder o Wi-Fi ou a câmera explica as demais, então prevalece.
void anotarFalha(Causa causa, int codigo) {
  if (queda.causa != CAUSA_NENHUMA && causa != CAUSA_WIFI && causa != CAUSA_CAPTURA) return;
  if (queda.causa >= CAUSA_CAPTURA && causa != CAUSA_CAPTURA) return;
  queda.causa = causa;
  queda.codigo = codigo;
  queda.rssi = WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0;
}

void reiniciarPlaca(const char* motivo) {
  queda.reinicios++;
  Serial.printf("reiniciando: %s (reinício seguido n. %lu)\n", motivo, (unsigned long)queda.reinicios);
  Serial.flush();
  delay(100);
  ESP.restart();
}

// No boot: por que a placa reiniciou?
void conferirReinicio() {
  if (queda.marca != QUEDA_MARCA || queda.causa >= TOTAL_CAUSAS) {
    queda = {};
    queda.marca = QUEDA_MARCA;
  }
  esp_reset_reason_t motivo = esp_reset_reason();
  Causa causa = CAUSA_ENERGIA;  // ligou agora: energia, cabo, botão ou gravação
  if (motivo == ESP_RST_SW) causa = (Causa)queda.causa;  // reinício pedido pelo firmware: já anotado
  else if (motivo == ESP_RST_BROWNOUT) causa = CAUSA_TENSAO;
  else if (motivo == ESP_RST_PANIC) causa = CAUSA_ERRO;
  else if (motivo == ESP_RST_TASK_WDT || motivo == ESP_RST_INT_WDT || motivo == ESP_RST_WDT) causa = CAUSA_TRAVOU;
  if (motivo != ESP_RST_SW) {
    queda.codigo = (int)motivo;
    queda.rssi = 0;
  }
  queda.causa = causa;
  queda.reiniciou = 1;
  Serial.printf("início: motivo %d, causa anotada: %s\n", (int)motivo, NOME_CAUSA[causa]);
}

void iniciarWatchdog() {
#if ESP_IDF_VERSION_MAJOR >= 5
  esp_task_wdt_config_t cfg = {};
  cfg.timeout_ms = WATCHDOG_S * 1000;
  cfg.trigger_panic = true;
  esp_task_wdt_reconfigure(&cfg);
#else
  esp_task_wdt_init(WATCHDOG_S, true);
#endif
  esp_task_wdt_add(NULL);  // esta tarefa (setup/loop)
}

// ===================== CÂMERA =====================
// Joga fora as fotos que já estavam nos buffers (antigas ou no tamanho anterior).
void descartarQuadros(int quantos) {
  for (int i = 0; i < quantos; i++) {
    camera_fb_t* fb = esp_camera_fb_get();
    if (!fb) return;  // já esperou uns 4 s: insistir só atrasa a recuperação
    esp_camera_fb_return(fb);
  }
}

bool iniciarCamera() {
  camera_config_t cfg = {};
  cfg.ledc_channel = LEDC_CHANNEL_0;
  cfg.ledc_timer = LEDC_TIMER_0;
  cfg.pin_d0 = CAM_D0;
  cfg.pin_d1 = CAM_D1;
  cfg.pin_d2 = CAM_D2;
  cfg.pin_d3 = CAM_D3;
  cfg.pin_d4 = CAM_D4;
  cfg.pin_d5 = CAM_D5;
  cfg.pin_d6 = CAM_D6;
  cfg.pin_d7 = CAM_D7;
  cfg.pin_xclk = CAM_XCLK;
  cfg.pin_pclk = CAM_PCLK;
  cfg.pin_vsync = CAM_VSYNC;
  cfg.pin_href = CAM_HREF;
  cfg.pin_sccb_sda = CAM_SIOD;
  cfg.pin_sccb_scl = CAM_SIOC;
  cfg.pin_pwdn = CAM_PWDN;
  cfg.pin_reset = CAM_RESET;
  cfg.xclk_freq_hz = 10000000;  // clock mais lento: menos chance de encher o buffer em 5 MP
  cfg.pixel_format = PIXFORMAT_JPEG;
  cfg.jpeg_quality = QUALIDADE_JPEG;
  // WHEN_EMPTY: a câmera só captura quando o firmware pede. Com LATEST, os buffers enchem
  // entre uma foto e outra e o driver gera "FB-OVF" e para de capturar.
  cfg.grab_mode = CAMERA_GRAB_WHEN_EMPTY;

  if (!psramFound()) {
    // Sem PSRAM não cabe nem uma foto pequena: o driver só repetiria "FB-OVF".
    Serial.println("PSRAM desligada: confira -DBOARD_HAS_PSRAM e memory_type = qio_opi no platformio.ini");
    return false;
  }
  // O driver reserva os buffers pelo tamanho informado aqui, então precisa ser o maior (5 MP, do cartão):
  // são 2 buffers de cerca de 1 MB na PSRAM. Logo abaixo a câmera passa para o tamanho do vídeo.
  cfg.frame_size = TAMANHO_CARTAO;
  cfg.fb_count = 2;
  cfg.fb_location = CAMERA_FB_IN_PSRAM;

  esp_err_t erro = esp_camera_init(&cfg);
  if (erro != ESP_OK) {
    Serial.printf("falha ao iniciar câmera: %s\n", esp_err_to_name(erro));
    return false;
  }

  sensor_t* s = esp_camera_sensor_get();
  if (!s) return false;
  if (IMAGEM_INVERTIDA) s->set_vflip(s, 1);
  if (IMAGEM_ESPELHADA) s->set_hmirror(s, 1);
  s->set_sharpness(s, 2);
  s->set_contrast(s, 1);
  s->set_framesize(s, TAMANHO_AO_VIVO);  // começa no tamanho do site
  descartarQuadros(2);
  return true;
}

// Move o filtro IR-cut: noite retira o filtro, dia recoloca. Um pulso curto em um sentido ou no outro.
void moverIrcut(bool retirarFiltro) {
  if (PINO_IRCUT_A < 0) return;
  digitalWrite(PINO_IRCUT_A, retirarFiltro ? HIGH : LOW);
  digitalWrite(PINO_IRCUT_B, retirarFiltro ? LOW : HIGH);
  delay(IRCUT_PULSO_MS);
  digitalWrite(PINO_IRCUT_A, LOW);  // desliga a bobina depois do pulso
  digitalWrite(PINO_IRCUT_B, LOW);
}

// Limite do ganho automático do OV5640: registradores 0x3A18/0x3A19, em 1/16 de vez.
// Não use set_gainceiling() com GAINCEILING_32X: o driver grava o número do enum (4) direto no
// registrador, o que limita o ganho a 0,25x e escurece a imagem.
void limitarGanho(sensor_t* s, int vezes) {
  int valor = constrain(vezes * 16, 16, 0x3FF);
  int erro = s->set_reg(s, 0x3A18, 0xFF, valor >> 8);
  if (erro == 0) erro = s->set_reg(s, 0x3A19, 0xFF, valor & 0xFF);
  if (erro != 0) Serial.println("falha ao ajustar o ganho da câmera");
}

// Modo noturno: filtro IR-cut e ajustes do sensor. O LED IR não é comandado aqui.
void aplicarModoNoturno(bool ativo) {
  moverIrcut(ativo);

  sensor_t* s = esp_camera_sensor_get();
  if (!s) return;
  if (ativo) {
    // Com luz infravermelha a cor sai errada (rosada), então à noite a imagem é sempre em P&B.
    s->set_special_effect(s, 2);  // 2 = tons de cinza
    limitarGanho(s, GANHO_MAX_NOITE);
    s->set_brightness(s, 1);
  } else {
    s->set_special_effect(s, 0);
    limitarGanho(s, GANHO_MAX_DIA);
    s->set_brightness(s, 0);
  }
}

// ===================== LUZ DA ESTUFA (RÁDIO, SITE E HORÁRIOS) =====================
// Aviso do controlador por ESP-NOW. Mudou aqui, mude igual em src/main.cpp do controlador.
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

portMUX_TYPE travaLuz = portMUX_INITIALIZER_UNLOCKED;  // o rádio recebe em outra tarefa
PacoteLuz ultimoPacote = {};
uint32_t ultimoPacoteEm = 0;
bool temPacote = false;
uint32_t redeEsperada = 0;

bool luzSite = false;
uint32_t luzSiteEm = 0;
bool temLuzSite = false;

int acendeMin = -1;  // horários de reserva, em minutos desde a meia-noite (-1 = ainda não sabe)
int apagaMin = -1;

enum FonteLuz { FONTE_NENHUMA, FONTE_RADIO, FONTE_SITE, FONTE_HORARIOS };
const char* const NOME_FONTE[] = {"nenhuma", "rádio", "site", "horários"};

void aoReceberPacote(const uint8_t* dados, int tamanho) {
  if (tamanho != (int)sizeof(PacoteLuz)) return;
  PacoteLuz p;
  memcpy(&p, dados, sizeof(p));
  if (p.marca != LUZ_RADIO_MARCA || p.versao != LUZ_RADIO_VERSAO || p.rede != redeEsperada) return;
  portENTER_CRITICAL(&travaLuz);
  ultimoPacote = p;
  ultimoPacoteEm = millis();
  temPacote = true;
  portEXIT_CRITICAL(&travaLuz);
}

#if ESP_IDF_VERSION_MAJOR >= 5
void aoReceberRadio(const esp_now_recv_info_t*, const uint8_t* dados, int tamanho) { aoReceberPacote(dados, tamanho); }
#else
void aoReceberRadio(const uint8_t*, const uint8_t* dados, int tamanho) { aoReceberPacote(dados, tamanho); }
#endif

void iniciarRadioLuz() {
  redeEsperada = resumoDaRede(SECRET_WIFI_SSID);
  esp_now_deinit();  // depois que o Wi-Fi religa o rádio, começa do zero
  if (esp_now_init() != ESP_OK || esp_now_register_recv_cb(aoReceberRadio) != ESP_OK) {
    Serial.println("rádio (ESP-NOW) não iniciou: a luz virá do site ou dos horários");
  }
}

void lerHorariosSalvos() {
  Preferences p;
  if (!p.begin("luz", true)) return;  // primeira vez: nada salvo ainda
  acendeMin = p.getInt("acende", -1);
  apagaMin = p.getInt("apaga", -1);
  p.end();
}

// Guarda os horários na flash só quando mudam.
void guardarHorarios(int acende, int apaga) {
  if (acende < 0 || acende >= 1440 || apaga < 0 || apaga >= 1440 || acende == apaga) return;
  if (acende == acendeMin && apaga == apagaMin) return;
  acendeMin = acende;
  apagaMin = apaga;
  Preferences p;
  p.begin("luz", false);
  p.putInt("acende", acende);
  p.putInt("apaga", apaga);
  p.end();
  Serial.printf("luz: horários salvos, acende %02d:%02d e apaga %02d:%02d\n", acende / 60, acende % 60, apaga / 60, apaga % 60);
}

bool horaValida(time_t t);

// Escolhe a melhor fonte disponível. Com FONTE_NENHUMA, 'acesa' não é alterada.
FonteLuz consultarLuz(bool& acesa) {
  portENTER_CRITICAL(&travaLuz);
  PacoteLuz p = ultimoPacote;
  bool radioOk = temPacote && millis() - ultimoPacoteEm < LUZ_RADIO_VALIDADE_MS;
  if (!radioOk) temPacote = false;
  portEXIT_CRITICAL(&travaLuz);
  if (radioOk) {
    guardarHorarios(p.acendeMin, p.apagaMin);
    acesa = p.luz == 1;
    return FONTE_RADIO;
  }

  if (temLuzSite && millis() - luzSiteEm >= LUZ_SITE_VALIDADE_MS) temLuzSite = false;
  if (temLuzSite) {
    acesa = luzSite;
    return FONTE_SITE;
  }

  time_t agora = time(nullptr);
  if (acendeMin >= 0 && apagaMin >= 0 && horaValida(agora)) {
    struct tm t;
    localtime_r(&agora, &t);
    int minuto = t.tm_hour * 60 + t.tm_min;
    acesa = acendeMin < apagaMin ? (minuto >= acendeMin && minuto < apagaMin)
                                 : (minuto >= acendeMin || minuto < apagaMin);  // passa da meia-noite
    return FONTE_HORARIOS;
  }
  return FONTE_NENHUMA;
}

// Sem nenhuma fonte, fica no modo em que está (ao ligar, dia).
void atualizarModoNoturno() {
  static int fonteAnterior = -1;
  bool acesa = !noite;
  FonteLuz fonte = consultarLuz(acesa);
  if (fonte != fonteAnterior) {
    fonteAnterior = fonte;
    Serial.printf("luz: fonte %s (%s)\n", NOME_FONTE[fonte], acesa ? "acesa" : "apagada");
  }
  if (noite == !acesa) return;
  noite = !acesa;
  aplicarModoNoturno(noite);
  Serial.printf("modo %s (fonte: %s)\n", noite ? "NOITE" : "DIA", NOME_FONTE[fonte]);
}

// Número inteiro de um campo da resposta do site, ou -1 se o campo não veio.
int numeroDaResposta(const String& resposta, const char* campo) {
  String chave = String("\"") + campo + "\":";
  int i = resposta.indexOf(chave);
  if (i < 0) return -1;
  i += chave.length();
  return isDigit(resposta.charAt(i)) ? (int)resposta.substring(i, i + 9).toInt() : -1;
}

// Resposta do camera_enviar.php: luz (0/1), luz_idade (s), acende e apaga (minutos do dia).
void lerLuzDoSite(const String& resposta) {
  int luz = numeroDaResposta(resposta, "luz");
  int idade = numeroDaResposta(resposta, "luz_idade");
  if (luz >= 0 && idade >= 0 && (uint32_t)idade < LUZ_SITE_VALIDADE_MS / 1000) {
    luzSite = luz == 1;
    luzSiteEm = millis() - (uint32_t)idade * 1000;
    temLuzSite = true;
  }
  // Com o rádio funcionando, os horários vêm direto do controlador.
  if (!temPacote) guardarHorarios(numeroDaResposta(resposta, "acende"), numeroDaResposta(resposta, "apaga"));
}

// ===================== REDE E HORA =====================
void conectarWifi() {
  if (WiFi.status() == WL_CONNECTED) return;
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);  // com o Wi-Fi dormindo, os avisos do controlador (ESP-NOW) se perdem
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);      // com mais de um ponto de acesso,
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);  // usa o de sinal mais forte
  WiFi.begin(SECRET_WIFI_SSID, SECRET_WIFI_PASSWORD);
  uint32_t inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < 15000) {
    alimentarWatchdog();
    delay(250);
  }
  if (WiFi.status() == WL_CONNECTED) Serial.printf("Wi-Fi ok | sinal %d dBm\n", (int)WiFi.RSSI());
  // Hora certa por NTP, com fuso de Brasília. Os nomes dos arquivos do cartão dependem disso.
  if (WiFi.status() == WL_CONNECTED && !ntpIniciado) {
    configTime(FUSO_SEGUNDOS, 0, "pool.ntp.org", "a.st1.ntp.br");
    ntpIniciado = true;
  }
}

// Só considera a hora válida depois que o NTP sincronizou (ano 2024 em diante).
bool horaValida(time_t t) {
  return t > 1700000000;
}

// Conexão com o site, mantida aberta entre as fotos: refazer o HTTPS a cada foto levaria mais
// tempo que o próprio envio.
WiFiClientSecure clienteSite;
HTTPClient httpSite;

int postarUmaVez(const char* pagina, uint8_t* corpo, size_t tamanho, const char* tipo,
                 const String& pedido, String& resposta) {
  httpSite.setReuse(true);
  if (!httpSite.begin(clienteSite, String(SECRET_HOSTINGER_BASE_URL) + pagina)) return -1;
  httpSite.setConnectTimeout(TIMEOUT_CONEXAO_MS);
  httpSite.setTimeout(TIMEOUT_ENVIO_MS);
  httpSite.addHeader("Content-Type", tipo);
  httpSite.addHeader("X-API-Key", SECRET_HOSTINGER_API_KEY);
  httpSite.addHeader("X-Camera-Versao", CAMERA_VERSAO);
  httpSite.addHeader("X-Camera-Noite", noite ? "1" : "0");
  if (temPacote && millis() - ultimoPacoteEm < LUZ_RADIO_RECENTE_MS) httpSite.addHeader("X-Camera-Luz", "radio");  // já sabe da luz: poupa consultas ao banco do site
  if (queda.causa != CAUSA_NENHUMA) {
    httpSite.addHeader("X-Camera-Queda", String(NOME_CAUSA[queda.causa]) + ";" + String((int)queda.codigo) + ";" +
                                         String((int)queda.rssi) + ";" + String((int)queda.reiniciou));
  }
  if (pedido.length() > 0) httpSite.addHeader("X-Pedido", pedido);
  alimentarWatchdog();
  int codigo = httpSite.POST(corpo, tamanho);
  // A resposta precisa ser lida até o fim para a conexão servir ao próximo envio.
  if (codigo > 0) resposta = httpSite.getString();
  httpSite.end();
  alimentarWatchdog();
  if (codigo > 0) ultimoContatoEm = millis();
  return codigo;
}

// Envia ao site pela conexão aberta. Devolve true só com resposta HTTP 200.
bool postar(const char* pagina, uint8_t* corpo, size_t tamanho, const char* tipo,
            const String& pedido, String& resposta) {
  bool reaproveitada = clienteSite.connected();
  int codigo = postarUmaVez(pagina, corpo, tamanho, tipo, pedido, resposta);
  if (codigo < 0 && reaproveitada) {
    // O servidor pode ter fechado a conexão parada: tenta uma vez com uma nova.
    clienteSite.stop();
    codigo = postarUmaVez(pagina, corpo, tamanho, tipo, pedido, resposta);
  }
  if (codigo == 200) return true;
  anotarFalha(codigo > 0 ? CAUSA_HTTP : (WiFi.status() == WL_CONNECTED ? CAUSA_REDE : CAUSA_WIFI), codigo);
  // Diagnóstico: motivo do erro do HTTPClient, memória livre e força do sinal.
  Serial.printf("envio falhou: HTTP %d (%s) | heap %lu | psram %lu | sinal %d dBm\n",
                codigo, codigo > 0 ? resposta.substring(0, 80).c_str() : httpSite.errorToString(codigo).c_str(),
                (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getFreePsram(), (int)WiFi.RSSI());
  clienteSite.stop();
  return false;
}

// Uma linha por minuto: mostra se o sinal ou a memória pioram antes de uma queda.
void resumirEnvios(uint32_t duracaoMs) {
  static uint32_t desde = 0, fotos = 0, soma = 0, maior = 0;
  if (desde == 0) desde = millis();
  fotos++;
  soma += duracaoMs;
  maior = max(maior, duracaoMs);
  if (millis() - desde < RESUMO_MS) return;
  Serial.printf("Rede: %lu fotos | envio médio %lu ms, maior %lu ms | sinal %d dBm | heap %lu (mínimo %lu)\n",
                (unsigned long)fotos, (unsigned long)(soma / fotos), (unsigned long)maior, (int)WiFi.RSSI(),
                (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getMinFreeHeap());
  desde = millis();
  fotos = soma = maior = 0;
}

// Sem resposta do site: religa o Wi-Fi e, se não bastar, reinicia a placa. Um site que responde com erro
// (HTTP 500, 401...) conta como contato: reiniciar a câmera não resolveria.
void vigiarConexao() {
  uint32_t sem = millis() - ultimoContatoEm;
  if (sem < VIGIA_RADIO_MS) {
    radioReligado = false;
    return;
  }
  uint32_t limite = queda.reinicios < REINICIOS_ANTES_DE_ESPACAR ? VIGIA_REINICIAR_MS : VIGIA_REINICIAR_ESPACADO_MS;
  if (sem >= limite) reiniciarPlaca("sem resposta do site");
  if (radioReligado && millis() - ultimoRadioEm < VIGIA_RADIO_REPETIR_MS) return;
  radioReligado = true;
  ultimoRadioEm = millis();
  Serial.printf("sem resposta do site há %lu s: religando o Wi-Fi\n", (unsigned long)(sem / 1000));
  clienteSite.stop();
  WiFi.disconnect(true);  // desliga o rádio
  delay(200);
  conectarWifi();
  iniciarRadioLuz();
}

// Envia a foto do vídeo e lê da resposta o ritmo, a luz e o pedido do cartão, se houver.
bool enviarFoto(camera_fb_t* fb) {
  String resposta;
  pedidoCartao = "";
  uint32_t inicioEnvio = millis();
  if (!postar("/camera_enviar.php", fb->buf, fb->len, "image/jpeg", "", resposta)) {
    envioOk = false;
    assistindo = false;  // volta ao ritmo lento até o site responder de novo
    return false;
  }
  if (!envioOk) Serial.printf("foto enviada ao site (%u KB)\n", (unsigned)(fb->len / 1024));
  envioOk = true;
  resumirEnvios(millis() - inicioEnvio);
  // Entregue: a queda, se houve, já foi informada.
  queda.causa = CAUSA_NENHUMA;
  queda.reiniciou = 0;
  queda.reinicios = 0;
  assistindo = resposta.indexOf("\"assistindo\":true") >= 0;
  lerLuzDoSite(resposta);
  int inicio = resposta.indexOf("\"pedido\":\"");
  if (inicio >= 0) {
    inicio += 10;
    int fim = resposta.indexOf("\"", inicio);
    if (fim > inicio) pedidoCartao = resposta.substring(inicio, fim);
  }
  return true;
}

// ===================== CARTÃO MICROSD =====================
bool iniciarCartao() {
  SD_MMC.setPins(SD_PINO_CLK, SD_PINO_CMD, SD_PINO_D0);
  if (!SD_MMC.begin("/sdcard", true)) {
    Serial.println("cartão SD não montou; sem gravação");
    return false;
  }
  Serial.printf("cartão SD ok: %llu MB no total\n", SD_MMC.totalBytes() / (1024ULL * 1024ULL));
  return true;
}

uint64_t megaLivres() {
  return (SD_MMC.totalBytes() - SD_MMC.usedBytes()) / (1024ULL * 1024ULL);
}

// Confere o nome com um modelo em que '0' vale qualquer algarismo e o resto precisa ser igual.
bool nomeNoModelo(const char* nome, const char* modelo) {
  for (; *modelo; nome++, modelo++) {
    if (*modelo == '0' ? (*nome < '0' || *nome > '9') : *nome != *modelo) return false;
  }
  return *nome == '\0';
}

// Só o último trecho do caminho (o nome pode vir com a pasta na frente).
String soNome(const char* caminho) {
  const char* barra = strrchr(caminho, '/');
  return String(barra ? barra + 1 : caminho);
}

// Apaga as fotos do dia mais antigo. SÓ mexe no que a câmera criou: pastas AAAA-MM-DD e, dentro delas,
// arquivos HHMM.jpg. Nunca apaga outras pastas do cartão, nem o dia de hoje.
bool apagarDiaMaisAntigo(const char* pastaHoje) {
  String maisAntigo = "";
  File raiz = SD_MMC.open("/");
  File entrada = raiz.openNextFile();
  while (entrada) {
    String nome = soNome(entrada.name());
    if (entrada.isDirectory() && nomeNoModelo(nome.c_str(), "0000-00-00") && strcmp(nome.c_str(), pastaHoje + 1) != 0 &&
        (maisAntigo.length() == 0 || nome < maisAntigo)) {
      maisAntigo = nome;
    }
    entrada.close();
    entrada = raiz.openNextFile();
  }
  raiz.close();
  if (maisAntigo.length() == 0) return false;

  String pasta = String("/") + maisAntigo;
  int apagadas = 0;
  File dir = SD_MMC.open(pasta.c_str());
  File arq = dir.openNextFile();
  while (arq) {
    String nome = soNome(arq.name());
    bool daCamera = !arq.isDirectory() && nomeNoModelo(nome.c_str(), "0000.jpg");
    arq.close();
    if (daCamera && SD_MMC.remove((pasta + "/" + nome).c_str())) apagadas++;
    arq = dir.openNextFile();
  }
  dir.close();
  bool pastaSaiu = SD_MMC.rmdir(pasta.c_str());  // só sai se ficou vazia
  Serial.printf("cartão com pouco espaço: apagadas %d fotos de %s\n", apagadas, maisAntigo.c_str());
  return apagadas > 0 || pastaSaiu;
}

// Salva a foto em /AAAA-MM-DD/HHMM.jpg.
bool salvarNoCartao(camera_fb_t* fb, time_t agora) {
  struct tm t;
  localtime_r(&agora, &t);
  char pasta[40];
  char caminho[72];
  snprintf(pasta, sizeof(pasta), "/%04d-%02d-%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
  snprintf(caminho, sizeof(caminho), "%s/%02d%02d.jpg", pasta, t.tm_hour, t.tm_min);

  for (int i = 0; i < 5 && megaLivres() < CARTAO_MIN_LIVRE_MB; i++) {
    alimentarWatchdog();
    if (!apagarDiaMaisAntigo(pasta)) break;
  }
  if (megaLivres() < CARTAO_RESERVA_MB) {
    Serial.println("cartão cheio com arquivos que não são da câmera: libere espaço nele");
    return false;
  }
  SD_MMC.mkdir(pasta);

  File f = SD_MMC.open(caminho, FILE_WRITE);
  if (!f) return false;
  size_t escritos = f.write(fb->buf, fb->len);
  f.close();
  return escritos == fb->len;
}

// Tira uma foto em 5 MP e grava no cartão. O tamanho do sensor é trocado só por este momento.
bool gravarFotoCartao(time_t agora) {
  sensor_t* s = esp_camera_sensor_get();
  if (!s) return false;
  s->set_framesize(s, TAMANHO_CARTAO);
  delay(400);  // dá tempo para o sensor ajustar a exposição no novo tamanho

  descartarQuadros(3);  // 2 ainda no tamanho do vídeo e a primeira após a troca, que costuma sair ruim

  bool ok = false;
  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb) Serial.println("a câmera não entregou a foto de 5 MP");
  if (fb) {
    ok = salvarNoCartao(fb, agora);
    esp_camera_fb_return(fb);
  }

  s->set_framesize(s, TAMANHO_AO_VIVO);  // volta ao tamanho do site
  descartarQuadros(2);                   // não manda ao site as fotos de 5 MP que sobraram
  return ok;
}

// ===================== FOTOS DO CARTÃO PELO SITE =====================
void responderPedido(const String& pedido, const String& json) {
  String resposta;
  bool ok = postar("/cartao_enviar.php", (uint8_t*)json.c_str(), json.length(), "application/json", pedido, resposta);
  Serial.printf("cartão: resposta %s: %s\n", ok ? "enviada" : "NÃO enviada", json.substring(0, 60).c_str());
}

// Lista os nomes de uma pasta que seguem o modelo, sem a extensão: {"itens":["0000","0030"]}.
String listarPasta(const char* pasta, const char* modelo, bool querPastas, size_t letras) {
  String json = "{\"itens\":[";
  File dir = SD_MMC.open(pasta);
  bool primeiro = true;
  if (dir && dir.isDirectory()) {
    bool ehPasta = false;
    String caminho = dir.getNextFileName(&ehPasta);
    while (caminho.length() > 0) {
      String nome = soNome(caminho.c_str());
      if (ehPasta == querPastas && nomeNoModelo(nome.c_str(), modelo)) {
        json += primeiro ? "\"" : ",\"";
        json += nome.substring(0, letras);
        json += "\"";
        primeiro = false;
      }
      caminho = dir.getNextFileName(&ehPasta);
    }
  }
  if (dir) dir.close();
  json += "]}";
  return json;
}

void enviarFotoDoCartao(const String& pedido, const char* caminho) {
  if (!SD_MMC.exists(caminho)) return responderPedido(pedido, "{\"erro\":\"nao_encontrada\"}");
  File f = SD_MMC.open(caminho);
  size_t tamanho = f ? f.size() : 0;
  if (tamanho == 0 || tamanho > FOTO_SITE_MAX) {
    if (f) f.close();
    return responderPedido(pedido, tamanho ? "{\"erro\":\"foto_grande\"}" : "{\"erro\":\"foto_danificada\"}");
  }
  uint8_t* dados = (uint8_t*)ps_malloc(tamanho);
  if (!dados) {
    f.close();
    return responderPedido(pedido, "{\"erro\":\"sem_memoria\"}");
  }
  size_t lidos = f.read(dados, tamanho);
  f.close();
  if (lidos == tamanho) {
    String resposta;
    if (postar("/cartao_enviar.php", dados, tamanho, "image/jpeg", pedido, resposta)) {
      Serial.printf("foto %s enviada ao site (%u KB)\n", caminho, (unsigned)(tamanho / 1024));
    }
  } else {
    responderPedido(pedido, "{\"erro\":\"foto_danificada\"}");
  }
  free(dados);
}

// Pedidos: "dias", "dia:AAAA-MM-DD" ou "foto:AAAA-MM-DD:HHMM". Qualquer outro é ignorado, então o site
// só alcança as fotos da câmera, nunca o resto do cartão.
void atenderPedidoCartao(const String& pedido) {
  const char* p = pedido.c_str();
  bool dias = strcmp(p, "dias") == 0;
  bool dia = nomeNoModelo(p, "dia:0000-00-00");
  bool foto = nomeNoModelo(p, "foto:0000-00-00:0000");
  if (!dias && !dia && !foto) return;
  Serial.printf("cartão: o site pediu %s\n", p);

  if (!cartaoOk) cartaoOk = iniciarCartao();  // cartão encaixado depois de ligar
  if (!cartaoOk) return responderPedido(pedido, "{\"erro\":\"sem_cartao\"}");

  if (dias) return responderPedido(pedido, listarPasta("/", "0000-00-00", true, 10));
  if (dia) return responderPedido(pedido, listarPasta((String("/") + pedido.substring(4)).c_str(), "0000.jpg", false, 4));
  String caminho = String("/") + pedido.substring(5, 15) + "/" + pedido.substring(16) + ".jpg";
  enviarFotoDoCartao(pedido, caminho.c_str());
}

// ===================== ARDUINO =====================
void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.printf("CULTIVO câmera %s\n", CAMERA_VERSAO);
  Serial.printf("PSRAM: %lu bytes %s\n", (unsigned long)ESP.getPsramSize(), psramFound() ? "(ok)" : "(NÃO DETECTADA)");
  conferirReinicio();

  if (PINO_IRCUT_A >= 0) {
    pinMode(PINO_IRCUT_A, OUTPUT);
    pinMode(PINO_IRCUT_B, OUTPUT);
    digitalWrite(PINO_IRCUT_A, LOW);
    digitalWrite(PINO_IRCUT_B, LOW);
  }

  if (!iniciarCamera()) {
    Serial.println("câmera não iniciou; reiniciando em 10 s");
    delay(10000);
    anotarFalha(CAUSA_CAPTURA, 0);
    reiniciarPlaca("câmera não iniciou");
  }
  aplicarModoNoturno(noite);  // o filtro fica onde parou ao desligar: começa sempre na posição de dia
  cartaoOk = iniciarCartao();
  clienteSite.setInsecure();  // HTTPS sem fixar certificado, igual ao firmware principal
  clienteSite.setHandshakeTimeout(TIMEOUT_TLS_S);
  iniciarWatchdog();
  setenv("TZ", "<-03>3", 1);  // Brasília: a hora sobrevive ao reinício, o fuso não (FUSO_SEGUNDOS só entra com o NTP)
  tzset();
  lerHorariosSalvos();
  conectarWifi();
  iniciarRadioLuz();  // depois do Wi-Fi ligado, mesmo que não tenha conectado
  ultimoContatoEm = millis();  // o vigia conta a partir daqui
}

void loop() {
  static uint32_t ultimoAoVivo = 0;
  alimentarWatchdog();
  atualizarModoNoturno();
  vigiarConexao();

  uint32_t intervalo = assistindo ? INTERVALO_ASSISTINDO_MS : INTERVALO_AO_VIVO_MS;
  if (millis() - ultimoAoVivo < intervalo) {
    delay(10);
    return;
  }
  ultimoAoVivo = millis();

  conectarWifi();

  // Cartão: uma foto em 5 MP no início de cada bloco de INTERVALO_CARTAO_MIN minutos.
  time_t agora = time(nullptr);
  if (cartaoOk && horaValida(agora)) {
    long bloco = (long)(agora / (INTERVALO_CARTAO_MIN * 60));
    if (bloco != ultimoBlocoGravado) {
      ultimoBlocoGravado = bloco;
      if (gravarFotoCartao(agora)) Serial.println("foto salva no cartão");
      else Serial.println("falha ao salvar no cartão");
    }
  }

  // Ao vivo: foto XGA enviada ao site.
  if (WiFi.status() != WL_CONNECTED) {
    anotarFalha(CAUSA_WIFI, 0);
    Serial.println("sem Wi-Fi; tentando de novo");
    return;
  }
  if (!assistindo) {
    // No ritmo lento, os 2 buffers guardam imagens de segundos atrás: descarta para enviar uma atual.
    descartarQuadros(2);
  }
  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb) {
    Serial.println("falha ao capturar imagem");
    anotarFalha(CAUSA_CAPTURA, 0);
    if (++falhasCaptura >= FALHAS_CAPTURA_ATE_REINICIAR) reiniciarPlaca("câmera travada");
    return;
  }
  falhasCaptura = 0;
  bool ok = enviarFoto(fb);
  esp_camera_fb_return(fb);

  if (ok && pedidoCartao.length() > 0) atenderPedidoCartao(pedidoCartao);
}
