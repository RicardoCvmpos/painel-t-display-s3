# Painel de mesa — LilyGO T-Display-S3

Transformei minha plaquinha LilyGO T-Display-S3, que antes rodava um NerdMiner,
num painel de mesa com cinco telas que alternam sozinhas a cada 10 segundos:

- **Relógio** — hora grande com segundos e data, sincronizado pela internet (NTP)
- **Clima** — temperatura e condições de Venâncio Aires/RS (API Open-Meteo)
- **Bitcoin** — preço em reais e dólares, variação de 24h (API pública da Binance)
- **Dólar** — quanto vale US$ 1,00 em reais, variação do dia e mínima/máxima
  (dólar comercial USD/BRL, API AwesomeAPI, atualiza a cada 5 minutos)
- **Moto à noite** — animação em estilo 16 bits de mim na minha moto preta,
  de capacete e farol aceso, com postes e faixa da rua passando. É desenhada
  pelo próprio código, sem imagem guardada na placa

![Tela da moto animada](imagens/tela-moto.gif)

![A tela da moto na plaquinha](imagens/tela-moto.jpg)

![Tela do dólar](imagens/tela-dolar.jpg)

![Tela do Bitcoin](imagens/tela-bitcoin.jpg)

## Como funciona

Na primeira vez que liga, a placa cria uma rede Wi-Fi própria chamada
`PainelRicardo`. Conectando nela pelo celular e abrindo `192.168.4.1`, aparece
uma página para escolher a rede da casa e digitar a senha. A placa salva os
dados e, nas próximas vezes, conecta sozinha.

Os dois botões da frente avançam e voltam de tela. Segurar o botão de avançar
por 1 segundo trava ou destrava a troca automática. Segurar os dois botões por
3 segundos apaga o Wi-Fi salvo e volta para a tela de configuração.

![Tela de configuração do Wi-Fi](imagens/configurar-wifi.jpg)

## Hardware e bibliotecas

- LilyGO T-Display-S3 (ESP32-S3, tela de 320×170)
- Arduino (core ESP32) com as bibliotecas TFT_eSPI e ArduinoJson
- Configuração da tela: `Setup206_LilyGo_T_Display_S3.h` da TFT_eSPI

## O que aprendi no caminho

- A T-Display comum e a T-Display-S3 são placas diferentes: gravar o firmware
  da comum na S3 deixa a tela preta e o USB conectando e desconectando sem parar.
- Nesse estado, o programa oficial LILYGO Spark grava o firmware de fábrica e
  tira a placa do loop. A placa não estava estragada.
- Cabo USB-C só de carga não serve para gravar: precisa ser cabo de dados.
- Nem toda API responde do mesmo jeito: a do clima usa um formato de resposta
  que precisou de um ajuste na leitura do JSON para funcionar.
- Tentei uma tela de contador de kills de jogo, com um leitor no PC lendo o
  número da tela. Não ficou confiável, então tirei e botei o dólar no lugar.
  Pro painel de mesa fez bem mais sentido.

## Como gravar

Dá para compilar o sketch na Arduino IDE (placa ESP32S3 Dev Module) ou gravar
um arquivo `.bin` pronto pelo navegador, com a ferramenta WebSerial da Adafruit,
sem instalar nada no computador. Na pasta `firmware` tem dois arquivos:

- `painel-ricardo-s3-completo.bin` — instalação do zero, offset `0`
  (pode apagar a placa antes, com o Erase).
- `painel-ricardo-s3-moto-atualizacao.bin` — só a atualização, offset `10000`
  e **sem** Erase, para manter o Wi-Fi já salvo na placa.

---

Projeto feito com colaboração de inteligência artificial no código.
Montado, testado e publicado por mim.
