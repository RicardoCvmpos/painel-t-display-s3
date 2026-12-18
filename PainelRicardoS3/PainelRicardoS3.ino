/*
  Painel do Ricardo - LilyGO T-Display S3 (ESP32-S3, tela 320x170)
  Relogio + clima de Venancio Aires + preco do BTC + dolar (USD/BRL)
  Sem a tela GAME/contador de kills das versoes anteriores.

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

enum TelaAtual { TELA_RELOGIO, TELA_CLIMA, TELA_BTC, TELA_DOLAR };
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
  for (int i = 0; i < 4; i++) {
    uint16_t corPonto = (i == (int)telaAtual) ? cor : COR_FRACO;
    tela.fillCircle(204 + i * 13, 12, 3, corPonto);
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

void desenhar() {
  switch (telaAtual) {
    case TELA_RELOGIO: desenharRelogio(); break;
    case TELA_CLIMA:   desenharClima();   break;
    case TELA_BTC:     desenharBTC();     break;
    case TELA_DOLAR:   desenharDolar();   break;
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
  int nova = ((int)telaAtual + direcao + 4) % 4;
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

  // Atualizacoes periodicas
  if (agora - ultimaBuscaBTC >= ATUALIZA_BTC_MS) {
    ultimaBuscaBTC = agora;
    buscarBTC();
  }
  // Se a primeira busca do dolar falhar, tenta de novo em 1 min
  // (sem martelar a API); depois de valer, so a cada 5 min.
  unsigned long intervaloDolar = dolar.valido ? ATUALIZA_DOLAR_MS : 60000UL;
  if (agora - ultimaBuscaDolar >= intervaloDolar) {
    ultimaBuscaDolar = agora;
    buscarDolar();
  }
  unsigned long intervaloClima = clima.valido ? ATUALIZA_CLIMA_MS : 30000UL;
  if (agora - ultimaBuscaClima >= intervaloClima) {
    ultimaBuscaClima = agora;
    buscarClima();
  }

  // Troca automatica de tela
  if (trocaAutomatica && agora - ultimaTrocaTela >= TROCA_TELA_MS) {
    trocarTela(+1);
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
