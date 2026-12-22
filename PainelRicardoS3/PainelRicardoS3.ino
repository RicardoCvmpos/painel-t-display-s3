/*
  Painel do Ricardo - LilyGO T-Display S3 (ESP32-S3, tela 320x170)
  Relogio + clima de Venancio Aires + preco do BTC + dolar (USD/BRL)
  + tela animada do Ricardo de moto a noite (16 bits, desenhada no codigo).

  Versao sem instalar nada no PC: grave o arquivo .bin pelo navegador
  (passo a passo no LEIA-ME.md). Na primeira vez, a plaquinha cria a rede
  Wi-Fi "PainelRicardo" para voce configurar o Wi-Fi da casa pelo celular.

  Botoes da placa:
  - Um botao avanca de tela, o outro volta.
  - Segurar o botao de avancar por 1 segundo liga/desliga a troca automatica.
  - Segurar os dois botoes por 3 segundos apaga o Wi-Fi salvo e volta
    para a tela de configuracao.
*/

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <TFT_eSPI.h>
#include <Preferences.h>
#include <FS.h>
using fs::FS;  // a TFT_eSPI esconde esse nome; o WebServer precisa dele
#include <WebServer.h>
#include <DNSServer.h>
#include <time.h>

// ===================== CONFIGURACAO =====================
// O Wi-Fi da casa e configurado pelo celular na primeira vez e fica
// salvo na memoria da plaquinha. Nao precisa mexer em nada aqui.
const char* NOME_REDE_CONFIG = "PainelRicardo";
String wifiSsid = "";
String wifiSenha = "";
Preferences preferencias;

// Venancio Aires - RS
const float LATITUDE  = -29.6143;
const float LONGITUDE = -52.1932;
const char* CIDADE = "Venancio Aires";

// Tempos de atualizacao
const unsigned long TROCA_TELA_MS   = 10000;       // troca de tela a cada 10 s
const unsigned long ATUALIZA_BTC_MS = 60000;       // BTC a cada 1 min
const unsigned long ATUALIZA_DOLAR_MS = 5UL * 60UL * 1000UL;  // dolar a cada 5 min
const unsigned long ATUALIZA_CLIMA_MS = 15UL * 60UL * 1000UL;  // clima a cada 15 min
// ========================================================

#define PINO_BOTAO_AVANCA 14
#define PINO_BOTAO_VOLTA  0
#define PINO_LUZ_TELA 38

TFT_eSPI tft = TFT_eSPI();
TFT_eSprite tela = TFT_eSprite(&tft);

// Cores
uint16_t COR_FUNDO, COR_TEXTO, COR_FRACO, COR_LARANJA, COR_AZUL, COR_VERDE, COR_VERMELHO, COR_CARTAO;

enum TelaAtual { TELA_RELOGIO, TELA_CLIMA, TELA_BTC, TELA_DOLAR, TELA_MOTO };
const int TOTAL_TELAS = 5;
TelaAtual telaAtual = TELA_RELOGIO;
bool trocaAutomatica = true;
bool precisaRedesenhar = true;

unsigned long ultimaTrocaTela = 0;
unsigned long ultimaBuscaBTC = 0;
unsigned long ultimaBuscaDolar = 0;
unsigned long ultimaBuscaClima = 0;
unsigned long ultimaTentativaWifi = 0;
int ultimoSegundoDesenhado = -1;
String statusClima = "ainda nao buscou";

// Dados do clima
struct Clima {
  bool valido = false;
  float temperatura = 0;
  float sensacao = 0;
  int umidade = 0;
  float vento = 0;
  int codigo = -1;
  float minima = 0;
  float maxima = 0;
  char atualizadoEm[9] = "--:--:--";
} clima;

// Dados do dolar comercial (USD/BRL, AwesomeAPI)
struct Dolar {
  bool valido = false;
  double compra = 0;        // bid: quanto pagam por US$ 1
  double venda = 0;         // ask
  double variacaoPct = 0;   // variacao do dia, em %
  double maxima = 0;
  double minima = 0;
  char atualizadoEm[9] = "--:--:--";
} dolar;
String statusDolar = "ainda nao buscou";

// Dados do BTC
struct Btc {
  bool valido = false;
  double precoBRL = 0;
  double precoUSD = 0;
  double variacao24h = 0;   // variacao do par BTC/BRL
  double maxima24h = 0;
  double minima24h = 0;
  char atualizadoEm[9] = "--:--:--";
} btc;

// ---------- Utilidades ----------

String formatarNumeroBR(double valor, int casas) {
  bool negativo = valor < 0;
  if (negativo) valor = -valor;

  long long parteInteira = (long long)valor;
  double fracao = valor - parteInteira;

  String inteiro = String((long)parteInteira);
  String agrupado = "";
  int contador = 0;
  for (int i = inteiro.length() - 1; i >= 0; i--) {
    agrupado = inteiro[i] + agrupado;
    contador++;
    if (contador == 3 && i > 0) {
      agrupado = "." + agrupado;
      contador = 0;
    }
  }

  String resultado = negativo ? "-" : "";
  resultado += agrupado;

  if (casas > 0) {
    long long multiplicador = 1;
    for (int i = 0; i < casas; i++) multiplicador *= 10;
    long long parteFracionaria = llround(fracao * multiplicador);
    if (parteFracionaria >= multiplicador) parteFracionaria = multiplicador - 1;
    String frac = String((long)parteFracionaria);
    while ((int)frac.length() < casas) frac = "0" + frac;
    resultado += "," + frac;
  }
  return resultado;
}

void guardarHoraAtual(char* destino, size_t tamanho) {
  struct tm info;
  if (getLocalTime(&info, 100)) {
    strftime(destino, tamanho, "%H:%M:%S", &info);
  }
}

bool buscarJson(const String& url, JsonDocument& doc, String* status = nullptr) {
  if (WiFi.status() != WL_CONNECTED) { if (status) *status = "sem Wi-Fi"; return false; }

  WiFiClientSecure clienteSeguro;
  WiFiClient clienteSimples;
  bool seguro = url.startsWith("https://");
  clienteSeguro.setInsecure();
  clienteSeguro.setTimeout(10000);
  clienteSimples.setTimeout(10000);

  HTTPClient http;
  http.setTimeout(10000);
  http.setUserAgent("PainelRicardo-TDisplay/1.0");
  bool comecou = seguro ? http.begin(clienteSeguro, url) : http.begin(clienteSimples, url);
  if (!comecou) { if (status) *status = "nao abriu a conexao"; return false; }

  int codigoHttp = http.GET();
  if (codigoHttp != HTTP_CODE_OK) {
    if (status) *status = "HTTP " + String(codigoHttp);
    http.end();
    return false;
  }

  String corpo = http.getString();
  http.end();
  DeserializationError erro = deserializeJson(doc, corpo);
  if (erro) {
    if (status) *status = String("JSON: ") + erro.c_str();
    return false;
  }
  if (status) *status = "ok";
  return true;
}

// ---------- Busca de dados ----------

bool buscarClima() {
  String url = "https://api.open-meteo.com/v1/forecast?latitude=" + String(LATITUDE, 4) +
               "&longitude=" + String(LONGITUDE, 4) +
               "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m" +
               "&daily=temperature_2m_max,temperature_2m_min" +
               "&timezone=America%2FSao_Paulo&forecast_days=1";

  JsonDocument doc;
  if (!buscarJson(url, doc, &statusClima)) {
    String urlHttp = url;
    urlHttp.replace("https://", "http://");
    JsonDocument doc2;
    String status2;
    if (!buscarJson(urlHttp, doc2, &status2)) {
      statusClima = statusClima + " / " + status2;
      precisaRedesenhar = true;
      return false;
    }
    doc = doc2;
  }

  JsonObject atual = doc["current"];
  if (atual.isNull()) return false;

  clima.temperatura = atual["temperature_2m"] | 0.0f;
  clima.sensacao    = atual["apparent_temperature"] | 0.0f;
  clima.umidade     = atual["relative_humidity_2m"] | 0;
  clima.vento       = atual["wind_speed_10m"] | 0.0f;
  clima.codigo      = atual["weather_code"] | -1;
  clima.maxima      = doc["daily"]["temperature_2m_max"][0] | 0.0f;
  clima.minima      = doc["daily"]["temperature_2m_min"][0] | 0.0f;
  clima.valido = true;
  guardarHoraAtual(clima.atualizadoEm, sizeof(clima.atualizadoEm));
  precisaRedesenhar = true;
  Serial.println("Clima atualizado.");
  return true;
}

bool buscarParBTC(const char* simbolo, double& preco, double& variacao, double& maxima, double& minima) {
  String url = String("https://data-api.binance.vision/api/v3/ticker/24hr?symbol=") + simbolo;
  JsonDocument doc;
  if (!buscarJson(url, doc, &statusClima)) {
    String urlHttp = url;
    urlHttp.replace("https://", "http://");
    JsonDocument doc2;
    String status2;
    if (!buscarJson(urlHttp, doc2, &status2)) {
      statusClima = statusClima + " / " + status2;
      precisaRedesenhar = true;
      return false;
    }
    doc = doc2;
  }

  preco    = String(doc["lastPrice"] | "0").toDouble();
  variacao = String(doc["priceChangePercent"] | "0").toDouble();
  maxima   = String(doc["highPrice"] | "0").toDouble();
  minima   = String(doc["lowPrice"] | "0").toDouble();
  return preco > 0;
}

void buscarBTC() {
  double precoBRL, variacao, maxima, minima;
  bool okBRL = buscarParBTC("BTCBRL", precoBRL, variacao, maxima, minima);

  double precoUSD, variacaoUSD, maximaUSD, minimaUSD;
  bool okUSD = buscarParBTC("BTCUSDT", precoUSD, variacaoUSD, maximaUSD, minimaUSD);

  if (okBRL) {
    btc.precoBRL = precoBRL;
    btc.variacao24h = variacao;
    btc.maxima24h = maxima;
    btc.minima24h = minima;
  }
  if (okUSD) btc.precoUSD = precoUSD;

  if (okBRL || okUSD) {
    btc.valido = true;
    guardarHoraAtual(btc.atualizadoEm, sizeof(btc.atualizadoEm));
    precisaRedesenhar = true;
    Serial.println("BTC atualizado.");
  }
}

bool buscarDolar() {
  // Dolar comercial USD/BRL. Sem chave; a resposta sem chave fica em
  // cache por 1 min no servidor, por isso buscamos so a cada 5 min.
  String url = "https://economia.awesomeapi.com.br/json/last/USD-BRL";
  JsonDocument doc;
  if (!buscarJson(url, doc, &statusDolar)) {
    precisaRedesenhar = true;
    return false;
  }

  JsonObject cotacao = doc["USDBRL"];
  if (cotacao.isNull()) {
    statusDolar = "resposta sem USDBRL";
    precisaRedesenhar = true;
    return false;
  }

  double compra = String(cotacao["bid"] | "0").toDouble();
  if (compra <= 0) {
    statusDolar = "cotacao zerada";
    precisaRedesenhar = true;
    return false;
  }

  dolar.compra = compra;
  dolar.venda = String(cotacao["ask"] | "0").toDouble();
  dolar.variacaoPct = String(cotacao["pctChange"] | "0").toDouble();
  dolar.maxima = String(cotacao["high"] | "0").toDouble();
  dolar.minima = String(cotacao["low"] | "0").toDouble();
  dolar.valido = true;
  guardarHoraAtual(dolar.atualizadoEm, sizeof(dolar.atualizadoEm));
  precisaRedesenhar = true;
  Serial.println("Dolar atualizado.");
  return true;
}

// ---------- Textos ----------

const char* descricaoClima(int codigo) {
  if (codigo == 0) return "Ceu limpo";
  if (codigo == 1) return "Quase limpo";
  if (codigo == 2) return "Parcialmente nublado";
  if (codigo == 3) return "Nublado";
  if (codigo == 45 || codigo == 48) return "Neblina";
  if (codigo >= 51 && codigo <= 55) return "Garoa";
  if (codigo == 56 || codigo == 57) return "Garoa gelada";
  if (codigo >= 61 && codigo <= 65) return "Chuva";
  if (codigo == 66 || codigo == 67) return "Chuva gelada";
  if (codigo >= 71 && codigo <= 77) return "Neve";
  if (codigo >= 80 && codigo <= 82) return "Pancadas de chuva";
  if (codigo == 85 || codigo == 86) return "Pancadas de neve";
  if (codigo == 95) return "Trovoada";
  if (codigo == 96 || codigo == 99) return "Trovoada com granizo";
  return "Sem dados";
}

const char* nomeDiaSemana(int dia) {
  const char* dias[] = {"domingo", "segunda-feira", "terca-feira", "quarta-feira",
                        "quinta-feira", "sexta-feira", "sabado"};
  return dias[dia % 7];
}

const char* nomeMes(int mes) {
  const char* meses[] = {"janeiro", "fevereiro", "marco", "abril", "maio", "junho",
                         "julho", "agosto", "setembro", "outubro", "novembro", "dezembro"};
  return meses[mes % 12];
}

// ---------- Desenho das telas ----------

void desenharCabecalho(const char* titulo, uint16_t cor) {
  tela.fillSprite(COR_FUNDO);
tela.fillRect(0, 0, 320, 30, COR_CARTAO);
  tela.setTextDatum(ML_DATUM);
  tela.setTextColor(cor, COR_CARTAO);
  tela.drawString(titulo, 11, 15, 2);

  // Pontinhos indicando a tela atual
  for (int i = 0; i < TOTAL_TELAS; i++) {
    uint16_t corPonto = (i == (int)telaAtual) ? cor : COR_FRACO;
    tela.fillCircle(198 + i * 13, 12, 3, corPonto);
  }

  // Indicador de Wi-Fi
  tela.setTextDatum(MR_DATUM);
  tela.setTextColor(WiFi.status() == WL_CONNECTED ? COR_VERDE : COR_VERMELHO, COR_CARTAO);
  tela.drawString(WiFi.status() == WL_CONNECTED ? "WiFi" : "sem WiFi", 253, 15, 1);
}

void desenharRelogio() {
  desenharCabecalho("RELOGIO", COR_AZUL);

  struct tm info;
  if (!getLocalTime(&info, 100)) {
    tela.setTextDatum(MC_DATUM);
    tela.setTextColor(COR_TEXTO, COR_FUNDO);
    tela.drawString("--:--", 160, 78, 7);
    tela.setTextColor(COR_FRACO, COR_FUNDO);
    tela.drawString("Sincronizando a hora...", 160, 128, 2);
    return;
  }

  char hora[6];
  strftime(hora, sizeof(hora), "%H:%M", &info);
  char segundos[4];
  strftime(segundos, sizeof(segundos), ":%S", &info);

  tela.setTextDatum(MC_DATUM);
  tela.setTextColor(COR_TEXTO, COR_FUNDO);
  tela.drawString(hora, 149, 73, 7);
  tela.setTextDatum(ML_DATUM);
  tela.setTextColor(COR_AZUL, COR_FUNDO);
  tela.drawString(segundos, 261, 88, 4);

  String data = String(nomeDiaSemana(info.tm_wday)) + ", " + String(info.tm_mday) +
                " de " + String(nomeMes(info.tm_mon));
  tela.setTextDatum(MC_DATUM);
  tela.setTextColor(COR_FRACO, COR_FUNDO);
  tela.drawString(data, 160, 121, 2);

  // Resumo no rodape: clima e BTC
  String resumo = "";
  if (clima.valido) resumo += String(clima.temperatura, 1) + " C";
  if (btc.valido) {
    if (resumo.length() > 0) resumo += "   |   ";
    resumo += "BTC " + String(btc.variacao24h >= 0 ? "+" : "") +
              formatarNumeroBR(btc.variacao24h, 2) + "%";
  }
  if (resumo.length() > 0) {
    tela.setTextColor(COR_LARANJA, COR_FUNDO);
    tela.drawString(resumo, 160, 151, 2);
  }
}

void desenharClima() {
  desenharCabecalho("CLIMA", COR_AZUL);
  tela.setTextDatum(MC_DATUM);

  if (!clima.valido) {
    tela.setTextColor(COR_TEXTO, COR_FUNDO);
    tela.drawString("Buscando o clima...", 160, 88, 4);
    tela.setTextColor(COR_FRACO, COR_FUNDO);
    tela.drawString(CIDADE, 160, 118, 2);
    tela.drawString(statusClima, 160, 142, 1);
    return;
  }

  tela.setTextColor(COR_FRACO, COR_FUNDO);
  tela.drawString(CIDADE, 160, 43, 2);

  // A fonte 6 so tem numeros, entao o "C" vai separado numa fonte menor
  String temp = String(clima.temperatura, 1);
  tela.setTextColor(COR_TEXTO, COR_FUNDO);
  tela.drawString(temp, 149, 78, 6);
  tela.setTextDatum(ML_DATUM);
  tela.drawString("C", 229, 63, 4);
  tela.setTextDatum(MC_DATUM);

  tela.setTextColor(COR_AZUL, COR_FUNDO);
  tela.drawString(descricaoClima(clima.codigo), 160, 113, 2);

  String detalhes = "Sensacao " + String(clima.sensacao, 1) + " C   Umidade " +
                    String(clima.umidade) + "%";
  tela.setTextColor(COR_FRACO, COR_FUNDO);
  tela.drawString(detalhes, 160, 133, 1);

  String minMax = "Vento " + String(clima.vento, 0) + " km/h   Min " +
                  String(clima.minima, 1) + " C   Max " + String(clima.maxima, 1) + " C";
  tela.drawString(minMax, 160, 149, 1);
  tela.drawString("atualizado " + String(clima.atualizadoEm), 160, 162, 1);
}

void desenharBTC() {
  desenharCabecalho("BITCOIN", COR_LARANJA);
  tela.setTextDatum(MC_DATUM);

  if (!btc.valido) {
    tela.setTextColor(COR_TEXTO, COR_FUNDO);
    tela.drawString("Buscando o preco...", 160, 88, 4);
    return;
  }

  tela.setTextColor(COR_FRACO, COR_FUNDO);
  tela.drawString("BTC / BRL", 160, 45, 2);

  String preco = "R$ " + formatarNumeroBR(btc.precoBRL, 0);
  tela.setTextColor(COR_TEXTO, COR_FUNDO);
  tela.drawString(preco, 160, 81, 4);

  uint16_t corVariacao = btc.variacao24h >= 0 ? COR_VERDE : COR_VERMELHO;
  String variacao = String(btc.variacao24h >= 0 ? "+" : "") +
                    formatarNumeroBR(btc.variacao24h, 2) + "% em 24h";
  tela.setTextColor(corVariacao, COR_FUNDO);
  tela.drawString(variacao, 160, 116, 4);

  tela.setTextColor(COR_FRACO, COR_FUNDO);
  tela.drawString("US$ " + formatarNumeroBR(btc.precoUSD, 0), 160, 136, 2);

  String detalhes = "Min R$ " + formatarNumeroBR(btc.minima24h, 0) +
                    "   Max R$ " + formatarNumeroBR(btc.maxima24h, 0) +
                    "   " + String(btc.atualizadoEm);
  tela.drawString(detalhes, 160, 159, 1);
}

void desenharDolar() {
  desenharCabecalho("DOLAR", COR_VERDE);
  tela.setTextDatum(MC_DATUM);

  if (!dolar.valido) {
    tela.setTextColor(COR_TEXTO, COR_FUNDO);
    tela.drawString("Buscando o dolar...", 160, 88, 4);
    tela.setTextColor(COR_FRACO, COR_FUNDO);
    tela.drawString(statusDolar, 160, 122, 1);
    return;
  }

  tela.setTextColor(COR_FRACO, COR_FUNDO);
  tela.drawString("US$ 1,00 vale", 160, 45, 2);

  String preco = "R$ " + formatarNumeroBR(dolar.compra, 4);
  tela.setTextColor(COR_TEXTO, COR_FUNDO);
  tela.drawString(preco, 160, 81, 4);

  uint16_t corVariacao = dolar.variacaoPct >= 0 ? COR_VERDE : COR_VERMELHO;
  String variacao = String(dolar.variacaoPct >= 0 ? "+" : "") +
                    formatarNumeroBR(dolar.variacaoPct, 2) + "% hoje";
  tela.setTextColor(corVariacao, COR_FUNDO);
  tela.drawString(variacao, 160, 116, 4);

  tela.setTextColor(COR_FRACO, COR_FUNDO);
  tela.drawString("dolar comercial  USD / BRL", 160, 139, 2);

  String detalhes = "Min R$ " + formatarNumeroBR(dolar.minima, 4) +
                    "   Max R$ " + formatarNumeroBR(dolar.maxima, 4) +
                    "   " + String(dolar.atualizadoEm);
  tela.drawString(detalhes, 160, 159, 1);
}


// ---------- Tela animada: Ricardo de moto a noite ----------
// Desenhada com formas simples (estilo 16 bits), sem imagem guardada:
// ceu, lua, postes e faixa da rua passam, a roda gira e o farol acende.

uint16_t corRGB(int r, int g, int b) { return tft.color565(r, g, b); }

void linhaGrossa(int x1, int y1, int x2, int y2, int largura, uint16_t cor) {
  int passos = max(abs(x2 - x1), abs(y2 - y1));
  if (passos == 0) passos = 1;
  for (int i = 0; i <= passos; i++) {
    int x = x1 + (x2 - x1) * i / passos;
    int y = y1 + (y2 - y1) * i / passos;
    tela.fillCircle(x, y, largura / 2, cor);
  }
}

void poligono(const int pontos[][2], int total, uint16_t cor) {
  for (int i = 1; i + 1 < total; i++) {
    tela.fillTriangle(pontos[0][0], pontos[0][1], pontos[i][0], pontos[i][1],
                      pontos[i + 1][0], pontos[i + 1][1], cor);
  }
}

void desenharMoto() {
  unsigned long agora = millis();
  // Distancias percorridas pelo cenario (pixels), em velocidades diferentes
  int distLonge = (agora * 28UL / 1000UL) % 80;
  int distPostes = (agora * 140UL / 1000UL) % 110;
  int distFaixa = (agora * 200UL / 1000UL) % 56;
  int bob = (int)lround(sin(agora / 140.0) * 1.5);

  // Ceu em faixas + estrelas + lua
  tela.fillRect(0, 0, 320, 38, corRGB(7, 9, 34));
  tela.fillRect(0, 38, 320, 34, corRGB(11, 16, 52));
  tela.fillRect(0, 72, 320, 32, corRGB(18, 24, 68));
  tela.fillRect(0, 104, 320, 20, corRGB(24, 30, 76));
  for (int i = 0; i < 60; i++) {
    int x = (i * 53 + 17) % 320;
    int y = (i * 29 + 5) % 86;
    tela.drawPixel(x, y, corRGB(220, 230, 255));
  }
  tela.fillCircle(286, 26, 14, corRGB(238, 232, 190));
  tela.fillCircle(294, 21, 12, corRGB(10, 14, 46));

  // Morros e predios ao fundo, passando devagar
  for (int x = -80; x < 400; x += 80) {
    int bx = x - distLonge;
    const int morro[][2] = {{bx, 112}, {bx + 28, 82}, {bx + 58, 112}};
    poligono(morro, 3, corRGB(16, 28, 54));
    tela.fillRect(bx + 55, 88, 17, 24, corRGB(13, 22, 48));
    tela.fillRect(bx + 60, 94, 4, 4, corRGB(255, 196, 80));
    tela.fillRect(bx + 60, 102, 4, 4, corRGB(255, 196, 80));
  }
  tela.fillRect(0, 110, 320, 14, corRGB(20, 42, 46));

  // Postes de luz passando
  for (int x = -110; x < 430; x += 110) {
    int px = x - distPostes;
    linhaGrossa(px, 124, px, 72, 3, corRGB(70, 82, 105));
    linhaGrossa(px, 72, px + 14, 72, 3, corRGB(70, 82, 105));
    tela.fillCircle(px + 15, 73, 9, corRGB(96, 78, 38));
    tela.fillCircle(px + 15, 73, 4, corRGB(255, 214, 110));
  }

  // Rua e faixa central
  tela.fillRect(0, 124, 320, 46, corRGB(28, 30, 40));
  tela.fillRect(0, 124, 320, 4, corRGB(52, 56, 70));
  for (int x = -56; x < 376; x += 56) {
    tela.fillRect(x - distFaixa, 148, 30, 4, corRGB(235, 220, 150));
  }

  // Feixe do farol (cor solida escura simula a transparencia)
  const int feixeFora[][2] = {{214, 96 + bob}, {320, 78}, {320, 132}, {214, 106 + bob}};
  poligono(feixeFora, 4, corRGB(86, 76, 36));
  const int feixeDentro[][2] = {{214, 98 + bob}, {320, 92}, {320, 120}, {214, 104 + bob}};
  poligono(feixeDentro, 4, corRGB(140, 122, 58));

  // Fumacinha do escapamento
  for (int k = 0; k < 3; k++) {
    int idade = (int)((agora / 14 + k * 14) % 42);
    int px = 88 - idade;
    int py = 132 + bob - idade / 5;
    tela.fillCircle(px, py, 2 + idade / 10, corRGB(105, 112, 130));
  }

  // Rodas com raios girando
  const int centrosRoda[2] = {122, 208};
  for (int r = 0; r < 2; r++) {
    int cx = centrosRoda[r];
    int cy = 140 + bob;
    tela.fillCircle(cx, cy, 18, corRGB(10, 10, 14));
    tela.drawCircle(cx, cy, 18, corRGB(70, 74, 88));
    tela.drawCircle(cx, cy, 17, corRGB(70, 74, 88));
    for (int raio = 0; raio < 4; raio++) {
      float angulo = agora / 78.0 + raio * PI / 2;
      linhaGrossa(cx, cy, cx + (int)(cos(angulo) * 14), cy + (int)(sin(angulo) * 14),
                  3, corRGB(105, 112, 130));
    }
    tela.fillCircle(cx, cy, 5, corRGB(150, 158, 175));
  }

  // Moto preta: balanca, garfo, motor, tanque, banco e rabeta
  linhaGrossa(122, 140 + bob, 158, 122 + bob, 6, corRGB(35, 38, 48));
  linhaGrossa(208, 140 + bob, 192, 94 + bob, 4, corRGB(120, 128, 145));
  linhaGrossa(202, 140 + bob, 188, 96 + bob, 3, corRGB(70, 76, 92));
  tela.fillRoundRect(146, 116 + bob, 36, 24, 4, corRGB(42, 46, 58));
  tela.drawRoundRect(146, 116 + bob, 36, 24, 4, corRGB(95, 102, 120));
  tela.fillCircle(165, 131 + bob, 7, corRGB(80, 88, 105));
  const int tanque[][2] = {{150, 108 + bob}, {178, 98 + bob}, {194, 104 + bob},
                           {186, 116 + bob}, {156, 118 + bob}};
  poligono(tanque, 5, corRGB(12, 12, 18));
  const int banco[][2] = {{116, 106 + bob}, {152, 104 + bob}, {154, 112 + bob}, {120, 114 + bob}};
  poligono(banco, 4, corRGB(16, 16, 22));
  const int rabeta[][2] = {{104, 112 + bob}, {122, 104 + bob}, {124, 112 + bob}, {110, 118 + bob}};
  poligono(rabeta, 4, corRGB(10, 10, 16));
  tela.fillRect(104, 110 + bob, 6, 5, corRGB(230, 40, 50));  // lanterna traseira
  const int frente[][2] = {{190, 92 + bob}, {214, 98 + bob}, {208, 114 + bob}, {190, 112 + bob}};
  poligono(frente, 4, corRGB(14, 14, 20));
  tela.fillRect(211, 98 + bob, 4, 5, corRGB(255, 250, 200));  // farol
  tela.drawPixel(213, 100 + bob, TFT_WHITE);
  linhaGrossa(192, 94 + bob, 182, 88 + bob, 3, corRGB(150, 158, 175));  // guidao

  // Piloto: perna de jeans, bota, jaqueta vermelha e braco
  linhaGrossa(148, 96 + bob, 168, 116 + bob, 10, corRGB(38, 62, 110));
  linhaGrossa(168, 116 + bob, 160, 134 + bob, 9, corRGB(38, 62, 110));
  tela.fillRect(154, 132 + bob, 16, 6, corRGB(20, 16, 14));
  linhaGrossa(146, 94 + bob, 164, 66 + bob, 17, corRGB(150, 34, 44));
  linhaGrossa(150, 92 + bob, 166, 68 + bob, 7, corRGB(190, 48, 58));
  linhaGrossa(162, 72 + bob, 184, 90 + bob, 8, corRGB(150, 34, 44));
  tela.fillCircle(184, 90 + bob, 5, corRGB(24, 20, 20));  // luva

  // Capacete: um circulo exato, vermelho em cima, preto embaixo, viseira azul
  int hx = 170, hy = 54 + bob;
  for (int dy = -17; dy <= 17; dy++) {
    int meia = (int)sqrt(17 * 17 - dy * dy);
    uint16_t cor = dy < 0 ? corRGB(210, 45, 55) : corRGB(18, 18, 26);
    tela.drawFastHLine(hx - meia, hy + dy, meia * 2 + 1, cor);
  }
  const int viseira[][2] = {{hx + 2, hy - 8}, {hx + 16, hy - 3}, {hx + 14, hy + 5}, {hx + 1, hy + 4}};
  poligono(viseira, 4, corRGB(140, 210, 245));
  tela.drawCircle(hx, hy, 17, corRGB(95, 102, 125));
}

void desenhar() {
  switch (telaAtual) {
    case TELA_RELOGIO: desenharRelogio(); break;
    case TELA_CLIMA:   desenharClima();   break;
    case TELA_BTC:     desenharBTC();     break;
    case TELA_DOLAR:   desenharDolar();   break;
    case TELA_MOTO:    desenharMoto();    break;
  }
  tela.pushSprite(0, 0);
  precisaRedesenhar = false;
}

void mostrarMensagem(const char* linha1, const char* linha2) {
  tela.fillSprite(COR_FUNDO);
  tela.setTextDatum(MC_DATUM);
  tela.setTextColor(COR_TEXTO, COR_FUNDO);
  tela.drawString(linha1, 160, 73, strlen(linha1) > 17 ? 2 : 4);
  tela.setTextColor(COR_FRACO, COR_FUNDO);
  tela.drawString(linha2, 160, 111, 2);
  tela.pushSprite(0, 0);
}

// ---------- Wi-Fi e hora ----------

bool conectarWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(wifiSsid.c_str(), wifiSenha.c_str());
  mostrarMensagem("Conectando no Wi-Fi", wifiSsid.c_str());

  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < 20000) {
    delay(250);
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("Wi-Fi conectado. IP: ");
    Serial.println(WiFi.localIP());
    // Fuso de Brasilia (UTC-3, sem horario de verao)
    configTzTime("<-03>3", "pool.ntp.org", "time.google.com");
    mostrarMensagem("Wi-Fi conectado!", "Buscando clima e BTC...");
    return true;
  }
  Serial.println("Nao conectou no Wi-Fi salvo. Abrindo configuracao.");
  return false;
}

// ---------- Configuracao do Wi-Fi pelo celular ----------

String escaparHtml(const String& texto) {
  String saida = texto;
  saida.replace("&", "&amp;");
  saida.replace("<", "&lt;");
  saida.replace(">", "&gt;");
  saida.replace("\"", "&quot;");
  return saida;
}

void abrirConfiguracaoWifi() {
  // Procura as redes por perto para montar a lista da pagina
  WiFi.mode(WIFI_AP_STA);
  int totalRedes = WiFi.scanNetworks();
  String opcoes = "";
  for (int i = 0; i < totalRedes && i < 20; i++) {
    String nome = WiFi.SSID(i);
    if (nome.length() == 0) continue;
    opcoes += "<option value=\"" + escaparHtml(nome) + "\">";
  }
  WiFi.scanDelete();

  WiFi.softAP(NOME_REDE_CONFIG);
  IPAddress ip = WiFi.softAPIP();

  DNSServer dns;
  dns.start(53, "*", ip);
  WebServer servidor(80);

  String pagina = "<!DOCTYPE html><html lang=\"pt-BR\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>Painel do Ricardo</title><style>"
    "body{font-family:sans-serif;background:#0a0c12;color:#f0f4f8;margin:0;padding:24px}"
    "h1{font-size:22px}label{display:block;margin:18px 0 6px;color:#8c96a5}"
    "input{width:100%;box-sizing:border-box;padding:14px;font-size:17px;border-radius:10px;"
    "border:1px solid #333;background:#181c28;color:#fff}"
    "button{width:100%;margin-top:24px;padding:16px;font-size:18px;border:0;border-radius:10px;"
    "background:#f7931a;color:#000;font-weight:bold}</style></head><body>"
    "<h1>Painel do Ricardo</h1>"
    "<p>Escolhe o Wi-Fi da tua casa (precisa ser rede <b>2.4 GHz</b>) e digita a senha. "
    "Fica salvo na plaquinha, so precisa fazer isso uma vez.</p>"
    "<form method=\"POST\" action=\"/salvar\">"
    "<label>Nome da rede</label>"
    "<input name=\"ssid\" list=\"redes\" required autocomplete=\"off\">"
    "<datalist id=\"redes\">" + opcoes + "</datalist>"
    "<label>Senha</label>"
    "<input name=\"senha\" type=\"password\" autocomplete=\"off\">"
    "<button type=\"submit\">Salvar e conectar</button></form></body></html>";

  servidor.on("/", [&]() { servidor.send(200, "text/html; charset=utf-8", pagina); });
  servidor.on("/salvar", HTTP_POST, [&]() {
    String novoSsid = servidor.arg("ssid");
    String novaSenha = servidor.arg("senha");
    novoSsid.trim();
    if (novoSsid.length() == 0) {
      servidor.send(400, "text/html; charset=utf-8", "Faltou o nome da rede. Volta e tenta de novo.");
      return;
    }
    preferencias.begin("painel", false);
    preferencias.putString("ssid", novoSsid);
    preferencias.putString("senha", novaSenha);
    preferencias.end();
    servidor.send(200, "text/html; charset=utf-8",
      "<meta charset=\"utf-8\"><body style=\"font-family:sans-serif;background:#0a0c12;color:#f0f4f8;padding:24px\">"
      "<h1>Salvo!</h1><p>A plaquinha vai reiniciar e conectar no teu Wi-Fi. "
      "Pode fechar esta pagina e voltar pra tua rede normal.</p></body>");
    delay(1200);
    ESP.restart();
  });
  servidor.onNotFound([&]() {
    servidor.sendHeader("Location", "http://192.168.4.1/", true);
    servidor.send(302, "text/plain", "");
  });
  servidor.begin();

  tela.fillSprite(COR_FUNDO);
  tela.setTextDatum(MC_DATUM);
  tela.setTextColor(COR_LARANJA, COR_FUNDO);
  tela.drawString("CONFIGURAR WI-FI", 160, 38, 4);
  tela.setTextColor(COR_TEXTO, COR_FUNDO);
  tela.drawString("No celular, conecta na rede", 160, 73, 2);
  tela.setTextColor(COR_AZUL, COR_FUNDO);
  tela.drawString(NOME_REDE_CONFIG, 160, 101, 4);
  tela.setTextColor(COR_FRACO, COR_FUNDO);
  tela.drawString("Depois abre 192.168.4.1 no navegador", 160, 133, 1);
  tela.drawString("e escolhe o Wi-Fi da casa (2.4 GHz)", 160, 151, 1);
  tela.pushSprite(0, 0);

  while (true) {
    dns.processNextRequest();
    servidor.handleClient();
    delay(5);
  }
}

// ---------- Botoes ----------

struct Botao {
  int pino;
  bool estavaApertado = false;
  unsigned long apertadoEm = 0;
};

Botao botaoAvanca = {PINO_BOTAO_AVANCA};
Botao botaoVolta  = {PINO_BOTAO_VOLTA};

void trocarTela(int direcao) {
  int nova = ((int)telaAtual + direcao + TOTAL_TELAS) % TOTAL_TELAS;
  telaAtual = (TelaAtual)nova;
  ultimaTrocaTela = millis();
  precisaRedesenhar = true;
}

unsigned long ambosApertadosDesde = 0;

void verificarBotoes() {
  bool avancaApertado = digitalRead(botaoAvanca.pino) == LOW;
  bool voltaApertado  = digitalRead(botaoVolta.pino) == LOW;
  unsigned long agora = millis();

  if (avancaApertado && voltaApertado) {
    if (ambosApertadosDesde == 0) ambosApertadosDesde = agora;
    if (agora - ambosApertadosDesde >= 3000) {
      preferencias.begin("painel", false);
      preferencias.remove("ssid");
      preferencias.remove("senha");
      preferencias.end();
      mostrarMensagem("Wi-Fi apagado", "Reiniciando para configurar...");
      delay(1200);
      ESP.restart();
    }
    return;
  }
  ambosApertadosDesde = 0;

  if (avancaApertado && !botaoAvanca.estavaApertado) botaoAvanca.apertadoEm = agora;
  if (!avancaApertado && botaoAvanca.estavaApertado) {
    if (agora - botaoAvanca.apertadoEm >= 1000) {
      trocaAutomatica = !trocaAutomatica;
      mostrarMensagem(trocaAutomatica ? "Troca automatica: LIGADA" : "Troca automatica: DESLIGADA",
                      "Segure o botao para mudar");
      delay(900);
      precisaRedesenhar = true;
    } else if (agora - botaoAvanca.apertadoEm > 40) {
      trocarTela(+1);
    }
  }
  botaoAvanca.estavaApertado = avancaApertado;

  if (voltaApertado && !botaoVolta.estavaApertado) botaoVolta.apertadoEm = agora;
  if (!voltaApertado && botaoVolta.estavaApertado && agora - botaoVolta.apertadoEm > 40) {
    trocarTela(-1);
  }
  botaoVolta.estavaApertado = voltaApertado;
}

// ---------- Programa principal ----------

void setup() {
  Serial.begin(115200);

  pinMode(PINO_LUZ_TELA, OUTPUT);
  digitalWrite(PINO_LUZ_TELA, HIGH);
  pinMode(PINO_BOTAO_AVANCA, INPUT_PULLUP);
  pinMode(PINO_BOTAO_VOLTA, INPUT_PULLUP);

  pinMode(15, OUTPUT); digitalWrite(15, HIGH);  // liga a alimentacao da placa S3
  tft.init();
  tft.setRotation(1);  // tela deitada: 320x170
  tft.fillScreen(TFT_BLACK);

  COR_FUNDO    = tft.color565(10, 12, 18);
  COR_CARTAO   = tft.color565(24, 28, 40);
  COR_TEXTO    = tft.color565(240, 244, 248);
  COR_FRACO    = tft.color565(140, 150, 165);
  COR_LARANJA  = tft.color565(247, 147, 26);
  COR_AZUL     = tft.color565(64, 170, 255);
  COR_VERDE    = tft.color565(46, 204, 113);
  COR_VERMELHO = tft.color565(231, 76, 60);

  tela.createSprite(320, 170);

  preferencias.begin("painel", true);
  wifiSsid = preferencias.getString("ssid", "");
  wifiSenha = preferencias.getString("senha", "");
  preferencias.end();

  if (wifiSsid.length() == 0 || !conectarWifi()) {
    abrirConfiguracaoWifi();  // so sai daqui reiniciando, apos salvar
  }
  buscarClima();
  buscarBTC();
  buscarDolar();

  ultimaBuscaClima = millis();
  ultimaBuscaBTC = millis();
  ultimaBuscaDolar = millis();
  ultimaTrocaTela = millis();
  precisaRedesenhar = true;
}

void loop() {
  unsigned long agora = millis();

  verificarBotoes();

  // Reconecta no Wi-Fi se cair (tenta a cada 30 s)
  if (WiFi.status() != WL_CONNECTED && agora - ultimaTentativaWifi > 30000) {
    ultimaTentativaWifi = agora;
    WiFi.disconnect();
    WiFi.begin(wifiSsid.c_str(), wifiSenha.c_str());
    precisaRedesenhar = true;
  }

  // Atualizacoes periodicas (adiadas enquanto a tela da moto esta rodando,
  // para a animacao nao travar; ao sair dela, a busca vencida acontece)
  if (telaAtual != TELA_MOTO && agora - ultimaBuscaBTC >= ATUALIZA_BTC_MS) {
    ultimaBuscaBTC = agora;
    buscarBTC();
  }
  // Se a primeira busca do dolar falhar, tenta de novo em 1 min
  // (sem martelar a API); depois de valer, so a cada 5 min.
  unsigned long intervaloDolar = dolar.valido ? ATUALIZA_DOLAR_MS : 60000UL;
  if (telaAtual != TELA_MOTO && agora - ultimaBuscaDolar >= intervaloDolar) {
    ultimaBuscaDolar = agora;
    buscarDolar();
  }
  unsigned long intervaloClima = clima.valido ? ATUALIZA_CLIMA_MS : 30000UL;
  if (telaAtual != TELA_MOTO && agora - ultimaBuscaClima >= intervaloClima) {
    ultimaBuscaClima = agora;
    buscarClima();
  }

  // Troca automatica de tela
  if (trocaAutomatica && agora - ultimaTrocaTela >= TROCA_TELA_MS) {
    trocarTela(+1);
  }

  // A moto redesenha a cada 50 ms (animacao)
  static unsigned long ultimoQuadroMoto = 0;
  if (telaAtual == TELA_MOTO && agora - ultimoQuadroMoto >= 50) {
    ultimoQuadroMoto = agora;
    precisaRedesenhar = true;
  }

  // O relogio redesenha a cada segundo
  if (telaAtual == TELA_RELOGIO) {
    struct tm info;
    if (getLocalTime(&info, 10) && info.tm_sec != ultimoSegundoDesenhado) {
      ultimoSegundoDesenhado = info.tm_sec;
      precisaRedesenhar = true;
    }
  }

  if (precisaRedesenhar) desenhar();

  delay(20);
}
