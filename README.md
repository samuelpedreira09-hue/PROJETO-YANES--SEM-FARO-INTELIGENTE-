# Onda Verde IoT

Maquete didática para o curso Técnico em Desenvolvimento de Sistemas do SENAI. Um ESP32 DevKit V1 controla dois semáforos consecutivos da **mesma avenida de mão única**. A controla a entrada do trecho; B controla a saída. As vias transversais não fazem parte desta maquete.

## Arquivos e ferramentas

- `platformio.ini`: ambiente `esp32dev`, Arduino e PubSubClient.
- `firmware/semaforo_perimetro.ino`: única cópia do programa do ESP32.
- `diagram.json`: ESP32, seis LEDs com resistores e dois HC-SR04.
- `wokwi.toml`: firmware e símbolos compilados pelo PlatformIO.
- `web/`: painel que abre diretamente no navegador, sem servidor ou build.

Instale no VS Code as extensões **PlatformIO IDE** e **Wokwi Simulator**. Abra **esta pasta** no VS Code. Na primeira utilização do Wokwi, pressione `F1`, escolha **Wokwi: Request a new License** e siga as instruções exibidas. A [documentação do Wokwi](https://docs.wokwi.com/vscode/getting-started) descreve a ativação. As ferramentas precisam de internet na primeira instalação e para acessar o broker MQTT.

## Compilar, simular e abrir o painel

1. Aguarde o PlatformIO preparar o ambiente. Clique em **Build** (ícone ✓ na barra do PlatformIO) ou execute `pio run` no terminal integrado.
2. Após a compilação, pressione `F1` e execute **Wokwi: Start Simulator**. O Wokwi lê `.pio/build/esp32dev/firmware.bin` e `.elf`; é preciso compilar novamente após mudar o firmware. Veja o [guia PlatformIO + Wokwi](https://docs.wokwi.com/vscode/platformio).
3. No circuito, clique em cada HC-SR04 para ajustar sua distância. Ambos começam em 100 cm.
4. Abra `web/index.html` diretamente no navegador. Não há `npm` nem servidor. O navegador precisa de internet para carregar o MQTT.js da CDN e conectar ao broker por WSS.
5. Observe o console serial do Wokwi, configurado para **115200 baud**, para ver passagens, trocas de modo e conexões. Se o painel disser **Aguardando ESP32**, confira a simulação, a rede e o prefixo MQTT.

O Wokwi usa a rede aberta `Wokwi-GUEST`. O ESP32 tenta conectar sem impedir o controle local dos LEDs. O navegador e o ESP32 se conectam independentemente ao broker público `broker.hivemq.com`.

## Pinagem

| Componente | GPIO do ESP32 |
| --- | --- |
| A verde / amarelo / vermelho | 13 / 12 / 14 |
| B verde / amarelo / vermelho | 27 / 26 / 25 |
| Sensor 1 (entrada), TRIG / ECHO | 5 / 18 |
| Sensor 2 (saída), TRIG / ECHO | 19 / 21 |

No **simulador**, cada LED tem um resistor de 220 Ω em série; os seis cátodos vão ao GND. Os sensores recebem 5 V de `VIN` e compartilham o GND com o ESP32. O diagrama liga os pinos ECHO diretamente para a simulação.

Em uma **bancada física**, confirme a tensão e a corrente da alimentação, mantenha o GND comum e use um resistor por LED. O ECHO de um HC-SR04 alimentado a 5 V pode sair em **5 V**; adapte **cada ECHO para 3,3 V** antes dos GPIO 18 e 21 (por exemplo, com divisor resistivo ou conversor de nível). Não copie a ligação direta do ECHO do Wokwi para o hardware real.

## O que observar

O ciclo `NORMAL` é A verde/B vermelho por 5 s, A amarelo/B vermelho por 2 s, A vermelho/B verde por 5 s e A vermelho/B amarelo por 2 s. O sensor 1 conta uma passagem ao medir menos de 12 cm e só rearma após medir pelo menos 15 cm. O painel mostra quantas passagens ocorreram **nos últimos 10 s**. A terceira inicia `ONDA_VERDE`: A abre imediatamente e B abre 2 s depois; aos 8 s o ciclo normal recomeça.

Se o sensor 2 ficar abaixo de 12 cm por 2 s contínuos, `BLOQUEADO` força A vermelho/B verde. A saída só libera após 1 s contínuo com pelo menos 15 cm. Leituras inválidas não são tratadas como zero nem confirmam ocupação/liberação. O bloqueio tem prioridade sobre comandos e ondas. O botão **Voltar ao automático** cancela uma onda ativa; no ciclo normal ele não reinicia o tempo da fase.

O prefixo MQTT é `senai/feira/samuel/onda-verde-01`, com tópicos `/status` e `/comando`. Se mais de uma equipe usar a maquete, escolha um prefixo próprio e altere **os dois lugares**: constantes `TOPIC_STATUS`/`TOPIC_COMMAND` no firmware e `PREFIXO` em `web/app.js`; compile novamente. O painel não muda as luzes após um clique até receber telemetria do ESP32. Após 4 s sem dados válidos, desabilita os comandos e avisa que o ESP32 está sem dados recentes.

## Roteiro de apresentação

| Passo | Ação | Resultado esperado |
| --- | --- | --- |
| 1 | Iniciar com os dois sensores a 100 cm e aguardar um ciclo. | As quatro fases de `NORMAL` aparecem, com uma luz acesa por semáforo. |
| 2 | Ajustar o sensor 1 para 8 cm por 3 s. | O contador sobe **uma** vez, mesmo com o objeto parado. |
| 3 | Voltar o sensor 1 para 30 cm; alternar 8/30 cm até três passagens em até 10 s. | `ONDA_VERDE`: A fica verde primeiro; B fica verde 2 s depois. |
| 4 | Aproximar rapidamente o sensor 2 e afastar; depois manter 8 cm por mais de 2 s. | A passagem rápida não bloqueia; a fila mantida ativa `BLOQUEADO`. |
| 5 | Durante o bloqueio, observar A vermelho/B verde; afastar para 30 cm. | Após 1 s de leitura livre, volta ao início de `NORMAL`. |
| 6 | Acionar a onda no painel e depois clicar **Voltar ao automático**. | As luzes reais do Wokwi e a telemetria acompanham os comandos. |
| 7 | Interromper a conexão do ESP32 ao broker com o procedimento abaixo, sem parar o Wokwi. | O ciclo e os sensores continuam locais. Após 4 s, o painel indica ausência de dados e desabilita comandos. |

### Demonstração reproduzível da perda do broker

No Windows, com a simulação **em execução**, abra um PowerShell **como administrador** e crie temporariamente uma regra de saída para a porta TCP 1883 usada pelo ESP32:

```powershell
New-NetFirewallRule -DisplayName 'OndaVerdeDemoMQTT' -Direction Outbound -Action Block -Protocol TCP -RemotePort 1883
```

Observe o console serial e os LEDs. A conexão MQTT existente pode levar alguns segundos para cair; aguarde até o painel mostrar **ESP32 sem dados recentes**. Ao terminar, remova a regra:

```powershell
Remove-NetFirewallRule -DisplayName 'OndaVerdeDemoMQTT'
```

Confirme no monitor serial a reconexão e a volta da telemetria. Se a regra não afetar a conexão na sua instalação, verifique qual processo do [gateway de rede do Wokwi para VS Code](https://docs.wokwi.com/vscode/project-config) faz a conexão de saída e bloqueie a porta 1883 para ele. **Fechar somente a aba do painel não testa a desconexão do ESP32.**
