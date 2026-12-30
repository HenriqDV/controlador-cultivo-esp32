<p align="center"><img src="docs/img/icone.png" alt="Ícone do Smart Demetra" width="128"></p>

# 🌿 Smart Demetra — automação de cultivo indoor (ESP32-S3)

Controla a **luz**, a **ventilação**, a **umidificação**, o **aquecimento**, a **irrigação** e a **trava da porta** de uma estufa. Mede **temperatura, umidade, solo, VPD e o nível da caixa d'água**, avisa pelo **Telegram** quando algo sai da faixa e mostra tudo, com **vídeo ao vivo** de dentro da estufa, num **painel web** que funciona no computador e no celular.

![Painel do Smart Demetra no computador e no celular](docs/img/capa.png)

> **Versão 10.1** · firmware do controlador **v2.17.0** · firmware da câmera **v1.5.0** · banco com migrações automáticas até a `015`.

## Novidades da versão 10.1

- 📷 **Vídeo da estufa no Início.** A cena desenhada deu lugar à imagem real de uma câmera ESP32-S3, vista de qualquer lugar.
- 🧹 **Início mais limpo.** Leituras e aparelhos ficam num painel compacto abaixo do vídeo, sem cobrir a imagem. A faixa ideal só aparece quando o valor sai dela.
- 🖼️ **Página Fotos da câmera.** Mostra e baixa as fotos em 5 MP gravadas no cartão microSD, sem tirar o cartão da câmera.
- 🌙 **Visão noturna.** O firmware da câmera controla o filtro IR-cut da lente e passa para preto e branco no escuro (ainda não testado com o filtro ligado).

Para atualizar a partir da versão 10, veja [Atualizando de uma versão anterior](#1-servidor-hostinger). Não há migração de banco nem mudança no firmware do controlador.

---

## O que o projeto faz

- 💡 **Luz automática por fase** — Vegetação 18/6 h ou floração 12/12 h. Você escolhe só a hora em que a luz acende, e o ESP32 confirma o horário em uso.
- 🌱 **Ciclo de cultivo** — Conta o dia do ciclo e troca de fase na hora ou numa data programada. No **Calendário de manejo** você também marca a data de início e fim de cada fase (germinação, muda, vegetação e floração).
- 📷 **Vídeo da estufa** — Imagem ao vivo da câmera na página Início, com o estado **real** da luz, do ventilador, da exaustão, do umidificador e do aquecedor ([detalhes](#câmera-da-estufa)).
- 🖼️ **Fotos no cartão** — Uma foto em 5 MP a cada 30 minutos, que você vê e baixa pelo painel.
- 📅 **Calendário de manejo** — Registre e agende aplicações (óleo de neem, chá de húmus etc.), com repetição a cada N dias e lembrete no Telegram.
- 🌡️ **Monitoramento** — Temperatura e umidade dentro e fora da estufa, umidade do solo (sensor capacitivo) e VPD avaliado pela fase ativa, gravados a cada 20 segundos.
- 🪣 **Caixa d'água** — Nível medido por um sensor ultrassônico à prova d'água RCWL-1655 acima da tampa, em litros e percentual dos 70 L, com aba própria no painel, aviso de nível baixo e **proteção da bomba**: abaixo de 10% a irrigação é desligada e bloqueada.
- 🔔 **Avisos no Telegram** — Leitura fora da faixa, caixa d'água baixa, dispositivo offline, timer não confirmado, resumo diário e lembrete de manejo às 08:00.
- 🌀 **8 relés** — Luz, irrigação (relé 1), ventilador, umidificador (relé 3), circulação de ar (relé 4: exaustores de entrada e de saída juntos), aquecedor, trava da porta e entrada de água da caixa (relé 7). O ESP32 informa o estado de todos ao ligar.
- ☁️ **Atualização do firmware pelo painel (OTA)** — Envie o `firmware.bin` na aba Dispositivo e instale no ESP32 pela internet, sem cabo ([detalhes](#atualização-do-firmware-pelo-painel-ota-firmware-2160)).
- 🚰 **Enchimento automático da caixa d'água** — O relé 7 abre a entrada de água quando a caixa chega no nível mínimo e fecha no máximo, os dois ajustáveis no painel ([detalhes](#enchimento-automático-da-caixa-dágua-firmware-2140)).
- 💨 **Clima por VPD** — Você escolhe a fase (germinação, muda, vegetação ou floração), e o umidificador mantém o VPD sempre dentro da faixa: liga antes do máximo e desliga antes do mínimo, sem liga/desliga curto e com trava de umidade. Funciona sem internet ([detalhes](#clima-por-vpd)).
- ⚡ **Painel ao vivo** — O ESP32 manda o estado atual (leituras e relés) a cada 5 s, e o painel mostra sem recarregar, só com a Hostinger ([detalhes](#painel-ao-vivo)).
- 🔐 **Acesso seguro** — Várias contas com código de convite, limite de tentativas e token próprio para o ESP32.
- 📶 **Configuração sem cabo** — Portal Wi-Fi **SmartDemetra-Setup** para escolher a rede e vincular o aparelho ao painel.
- 🖥️ **Uso local** — Display OLED e botões no aparelho, que continuam funcionando sem internet.
- 🔋 **Sem perder estado** — Relés, fase, horários e duração do modo manual ficam na memória do relógio (RTC), mesmo se faltar energia.

---

## Como funciona

![Arquitetura: navegador, Hostinger, controlador e câmera](docs/img/arquitetura.png)

1. O **ESP32** lê os sensores e envia uma leitura a cada 20 segundos para o servidor na **Hostinger**, identificado pelo seu **token do hardware**. Essa é a leitura que fica no histórico.
2. A cada **5 segundos** o ESP32 também manda o **estado atual** (leituras, fase, luz e relés). O servidor guarda só o último, e o painel mostra ao vivo.
3. No **painel**, cada ação grava um comando numa **fila** no banco de dados.
4. O ESP32 consulta essa fila a cada **4 segundos**, aplica o comando e confirma de volta, e o painel mostra se a confirmação chegou.
5. Um **cron** roda no servidor a cada minuto. Ele faz as trocas de fase programadas e envia os avisos do Telegram.
6. A **câmera** é uma placa separada. Ela envia as imagens ao servidor, que guarda só a última, e o painel mostra em sequência.

O controlador e a câmera só fazem conexões de saída, então não é preciso abrir portas no roteador e o painel funciona de qualquer lugar. No controlador, toda a rede roda numa tarefa própria no **núcleo 0** do ESP32-S3, com a conexão HTTPS reaproveitada entre as requisições. O `loop()` (sensores, relés, OLED, botões e clima por VPD) fica no núcleo 1 e nunca espera o servidor.

---

## O painel

### Início
A página abre com o **vídeo da câmera** de dentro da estufa, inteiro e sem desenhos por cima.

- **Selos:** **Ao vivo** e a fase com o dia (ex.: Germinação · dia 20). Se a câmera ou o controlador parar de enviar, um selo vermelho diz há quanto tempo.
- **Sino:** mostra os pontos de atenção num popup centralizado.
- **Ampliar:** o botão no canto do vídeo abre a imagem em tela cheia.
- **Leituras:** temperatura, umidade, VPD e solo. Fora da faixa, o valor fica amarelo e a faixa ideal aparece embaixo.
- **Aparelhos:** luz (com a hora de ligar ou apagar), ventilador, exaustão, umidificador e aquecedor. Colorido é ligado, apagado é desligado, e o estado também aparece escrito.
- **No computador (a partir de 1280 px):** o vídeo fica fixo à esquerda e os cards à direita: ambiente interno (6 h, 3 h ou 1 h), externo, solo, caixa d'água (litros, percentual e autonomia), luz acesa × apagada e tempo ligado de cada equipamento. No celular, os cards vêm abaixo do vídeo.

A fase de hoje vem do **Calendário de manejo** (a fase cujo período contém hoje). Sem fase no calendário, vale o modo do ESP32. Se o ESP32 já estiver em floração, ela prevalece sobre uma fase anterior do calendário.

Se o sensor de solo (capacitivo) ou o da caixa d'água não responder três vezes seguidas, a barra mostra **"Sensor sem leitura"**. A barra da **caixa d'água** fica em alerta abaixo do nível configurado.

![Página Início](docs/img/painel-inicio.png)

*Telas reais do painel com dados de exemplo. A imagem da câmera é uma ilustração.*

### Fotos da câmera
Mostra as fotos que a câmera grava no cartão microSD. Escolha o dia e a hora; as setas passam para a anterior ou a próxima, e **Baixar foto** salva o arquivo original. O botão **Atualizar** lê o cartão de novo.

A foto vem do cartão na hora do pedido, então a primeira abertura leva alguns segundos. Depois ela fica guardada no servidor (as 100 últimas) e abre na hora, mesmo com a câmera desligada. A página só lê: não apaga nada e não mostra outros arquivos do cartão.

![Página Fotos da câmera](docs/img/painel-fotos.png)

### Calendário de manejo
Calendário mensal para registrar o que foi aplicado em cada dia e agendar as próximas aplicações.

- **Produtos:** vem com 10 produtos (óleo de neem, chá de húmus etc.) e você cadastra outros. Cada registro aceita observação e vários produtos.
- **Feito ou agendado:** um registro futuro fica como **agendado**; no dia, é só dar o check. Pendências passadas aparecem como **atrasadas**.
- **Repetição:** escolha repetir a cada 3, 7 ou 14 dias (ou outro número). Ao dar o check, a próxima aplicação é criada sozinha; desfazer o check apaga a próxima pendente.
- **Fases do cultivo:** informe início e fim de cada fase. O calendário pinta os dias de cada fase e o Início mostra a fase de hoje. Deixe o fim em branco enquanto a fase estiver em andamento.
- **Lembrete:** às 08:00 o Telegram avisa o que está pendente ou atrasado (interruptor próprio em Configurações → Notificações).

![Página Calendário de manejo](docs/img/painel-calendario.png)

### Relógio de eventos
As últimas 24 horas num relógio. A faixa de luz segue o fotoperíodo da fase ativa (18/6 na vegetação, 12/12 na floração). O aquecedor e o umidificador têm anéis próprios: cada trecho pintado é um período ligado, com o VPD no início e no fim. No umidificador, o detalhe mostra a regra do clima por VPD e o motivo de cada ação (ponto de ligar, ponto de desligar, borda da faixa ou trava), com a leitura do sensor naquele momento. Porta, avisos, trocas de fase e ajustes das automações aparecem como pontos. No topo, um resumo das 24h que também filtra; embaixo, a lista separada em Hoje e Ontem.

![Página Relógio de eventos](docs/img/painel-relogio.png)

### Fotoperíodo
É a central dos timers e da fase:

- **Quatro cards de resumo:** fase ativa com o dia do ciclo, luz agora, próxima mudança e **Timer no ESP32**. Este último mostra se o timer está confirmado, aguardando ou divergente.
- **Card de cada fase:** você escolhe a hora em que a luz acende, e a hora de apagar é calculada mantendo 18/6 ou 12/12.
- **Fase inativa:** tem a seção **Troca de fase**, para ativar agora ou programar uma data. A troca acontece no primeiro horário de luz desse dia.

![Página Fotoperíodo](docs/img/painel-fotoperiodo.png)

### Caixa d'água
Nível da caixa ao vivo, medido pelo RCWL-1655 acima da tampa: desenho da caixa em escala de litros com a linha de 70 L e a do aviso mínimo, volume atual, altura da água, quanto falta para encher, variação em 24 h e o gráfico das últimas 24 horas. Abaixo de 10% a irrigação fica bloqueada para proteger a bomba.

![Página Caixa d'água](docs/img/painel-caixa.png)

### Comandos
Modo de cultivo, clima por VPD (fase, medidor do VPD atual com os pontos de ligar e desligar, estado do umidificador, faixa, trava e tempo mínimo), luz automática ou manual, liberação da porta e interruptores dos relés. Cada interruptor mostra o estado real e há quanto tempo está assim. Um comando manual no umidificador pausa o clima por VPD. Com a caixa d'água abaixo de 10%, o card da irrigação aparece como **Bloqueada**. O card **Caixa d'água · enchimento** liga e desliga o enchimento automático e ajusta os níveis mínimo e máximo. A troca de fase fica no Fotoperíodo.

![Página Comandos](docs/img/painel-comandos.png)

### Histórico e VPD
Gráficos de temperatura, umidade, solo e **VPD** em 24 h, 7 dias ou 30 dias. O botão **Exportar CSV** baixa o período escolhido, com o estado da luz. O CSV usa `;` e vírgula decimal e abre direto no Excel em português.

![Gráfico de VPD com faixas](docs/img/painel-historico-vpd.png)

| VPD (kPa) | Zona | Cor |
|---|---|---|
| < 0,4 | Muito úmido (risco de fungo) | Rosa fraco |
| 0,4 – 0,8 | Propagação / vegetativo inicial | Rosa forte |
| 0,8 – 1,2 | Ideal na vegetação (padrão) | Verde |
| 1,2 – 1,6 | Ideal na floração (padrão) | Amarelo |
| > 1,6 | Muito seco (estresse hídrico) | Rosa forte |

As faixas ideais de cada fase podem ser ajustadas em Configurações.

### Dispositivo
- **Status do ESP32:** modelo, MAC, firmware, último contato, sinal Wi-Fi e tempo ligado.
- **Token do hardware:** o banco guarda só o hash, e o token completo aparece uma única vez. Os botões **Gerar novo** e **Revogar** pedem confirmação.
- **Vincular novo dispositivo:** gera um código de uso único, válido por 30 min, para colar no portal Wi-Fi do ESP32.
- **Atividade recente:** timer confirmado, reconexões, reinícios, troca de firmware e sensor de solo.

![Página Dispositivo](docs/img/painel-dispositivo.png)

### Configurações
- **Painel:** nome do cultivo, página inicial, atualização automática (5, 10 ou 30 s, ou 1, 2, 5 ou 10 min; padrão 5 s) e período padrão do histórico. Cada atualização é leve: o painel pergunta ao `ao_vivo.php` o que mudou e só busca leituras novas ou eventos quando há algo novo. A carga completa acontece ao abrir, depois de ações e a cada 5 min.
- **Faixas de alerta:** solo, temperatura e umidade interna (mínimo e máximo), VPD ideal por fase (a mesma faixa usada pelo clima por VPD), alerta da caixa d'água (padrão 20%) e o tempo para considerar o dispositivo sem dados. O servidor valida tudo e aceita vírgula decimal.
- **Notificações:** conexão com o Telegram, mensagem de teste e os interruptores de aviso.
- **Luz:** duração do modo manual (15, 30, 60 ou 120 min). O valor é enviado ao ESP32, e o painel mostra quando ele aplicou.
- **Conta e usuários:** troca de senha. O administrador também gerencia o código de convite e as contas.

![Página Configurações](docs/img/painel-configuracoes.png)

### No celular
O mesmo painel se adapta à tela do celular, com o menu recolhido no botão ☰ e um atalho para o Calendário na barra do topo.

![Painel no celular](docs/img/painel-celular.png)

---

## Notificações pelo Telegram

| Aviso | Quando chega |
|---|---|
| Leitura fora da faixa | Temperatura, umidade, solo ou VPD saem da faixa (avaliado a cada leitura) |
| Caixa d'água baixa | O nível fica abaixo do alerta configurado (padrão 20%); avisa de novo ao reabastecer |
| Dispositivo offline | Passou o tempo de "Dispositivo sem dados" sem leituras |
| Timer não confirmado | O ESP32 não confirmou o timer da fase ativa em 5 min, ou usa um horário diferente |
| Resumo diário | Às 08:00: médias do dia anterior, nível da caixa d'água e dia do ciclo (desligado por padrão) |
| Manejo do dia | Às 08:00, uma vez por dia: aplicações pendentes ou atrasadas do calendário (ligado por padrão) |

Cada tipo de aviso chega no máximo uma vez a cada 30 min. Quando a situação volta ao normal, chega um aviso de **"normalizado"**. Todos os envios ficam registrados no Relógio de eventos.

Para conectar: crie um bot no **@BotFather** e coloque o token no `config.php`. Depois clique em **Configurações → Notificações → Conectar**, abra o link no celular e toque em **Iniciar**.

---

## Acesso e contas

![Telas de login, cadastro, erro, cadastro concluído e carregamento](docs/img/telas-de-acesso.png)

- **Login** com usuário ou e-mail e a opção **Lembrar de mim**, que vale 30 dias.
- **Cadastro** protegido por **código de convite**, que o administrador gera em Configurações → Usuários. Sem código, ninguém consegue se cadastrar.
- **Administrador principal:** é o usuário do `config.php`. No primeiro acesso ele vira uma conta no banco, e a senha pode ser trocada no painel. Se esquecer a senha, gere um hash novo no `config.php`: ele volta a valer.
- **Esqueci a senha:** o administrador gera uma senha temporária, e a pessoa troca depois em Configurações.
- **Alterar senha** desconecta os outros aparelhos, inclusive os que usam "Lembrar de mim".
- **Limite de tentativas:** 5 erros para o mesmo usuário, ou 20 erros de um mesmo IP, bloqueiam novas tentativas por 15 minutos.
- Os formulários são protegidos contra CSRF, e as senhas e tokens ficam só como hash no banco.

---

## Hardware

![Ligação do hardware do controlador e da câmera](docs/img/hardware.png)

**Calibre no seu hardware** (em `src/main.cpp`):

| Ajuste | Para quê |
|---|---|
| `SOLO_MV_SECO` / `SOLO_MV_UMIDO` | Sensor de solo **capacitivo v1.2**: milivolts no ar e na água (veja "Solo - mV" no monitor serial) |
| `AGUA_SENSOR_ATE_FUNDO_CM` | Caixa d'água: o "sensor mede" do painel com a caixa **vazia** (zero da medição; hoje 52,5 cm). Calibre pelo sensor, não pela trena |
| `AGUA_LITROS_POR_CM` / `CAIXA_CAPACIDADE_L` | Litros por cm de água, calibrado: coloque uma quantidade conhecida (ex.: 20 L) na caixa vazia e divida pelos cm que o "sensor mede" diminuiu (hoje 2,062 L/cm). 70 L = 100% |
| `MARGEM_ACAO_FRACAO` / `MARGEM_URGENTE_FRACAO` | Clima por VPD: onde o umidificador liga e desliga dentro da faixa (25%) e onde age na hora (10% das bordas) |
| `RELE_ATIVO_EM_BAIXO` | Troque para `false` se os relés ligarem invertidos |
| `WOKWI_SIMULATION` | `0` no hardware, `1` no simulador Wokwi |

**Sensores:**
- **Solo — Capacitive Soil Moisture Sensor v1.2:** VCC em 3,3 V, GND e AOUT no **GPIO6**. A saída cai com a umidade (~2,7 V no ar, ~1,1 V na água). Enterre só até a linha branca da placa.
- **Temperatura e umidade interna — SHT40:** é a leitura usada pelo clima por VPD. Deixe o sensor longe da saída de névoa do umidificador.
- **Caixa d'água — RCWL-1655 (à prova d'água):** no modo padrão (GPIO, sem resistor de modo) funciona como o HC-SR04. VCC em **3,3 V**, GND, TRIG no **GPIO12** e ECHO no **GPIO13** **direto, sem divisor** (o ECHO sai na tensão de VCC; se alimentar em 5 V, use o divisor ECHO → 1 kΩ → GPIO13 → 2 kΩ → GND). Mede a cada 10 s (mediana de 5 medições espaçadas de 100 ms, com compensação de temperatura).
  - **Zona cega de ~20 cm:** o sensor fica no topo de um **suporte em pirâmide acima da borda**, com as paredes abrindo para baixo (assim o som que bate nelas não volta para o sensor) e a base apoiada numa abertura do mesmo tamanho. Com a caixa vazia o sensor mede 52,5 cm; cheia (70 L = 32,9 cm de água), ~19,6 cm. Evite suportes em tubo ou pote estreito: as paredes devolvem eco e o sensor mede errado. Se mudar o suporte, esvazie a caixa e coloque o novo "sensor mede" em `AGUA_SENSOR_ATE_FUNDO_CM`.
  - Se o sensor ficar perto demais da água, o monitor serial avisa "agua na zona cega" e o painel mostra sem leitura. **Proteção da bomba:** com a caixa abaixo de 10%, o ESP32 desliga a irrigação e recusa ligá-la (pelo painel ou pelo OLED) até reabastecer.

**Câmera (placa separada):**

| Peça | Ligação no ESP32-S3 CAM |
|---|---|
| Filtro IR-cut da lente (2 fios) | Por uma ponte H **DRV8833**: **GPIO 41** → IN1, **GPIO 42** → IN2, 3V3 → EEP, 5 V → VCC, GND → GND; OUT1 e OUT2 nos fios da lente. Nunca direto nos pinos |
| Cartão microSD (FAT32) | Conector da placa (GPIO 38, 39 e 40). Use um cartão só para a câmera |
| Iluminador infravermelho 940 nm | Fonte própria de 12 V. Não liga no ESP32: acende sozinho no escuro |

A câmera não usa sensor de luz: o controlador informa se a luz está acesa (veja [Visão noturna](#visão-noturna)). As duas placas precisam estar no **mesmo Wi-Fi**.

---

## Câmera da estufa

Placa **ESP32-S3 CAM N16R8** com sensor **OV5640**, num projeto PlatformIO próprio na pasta [`esp32cam/`](esp32cam/README.md). O controlador funciona normalmente sem ela.

| Função | Como funciona |
|---|---|
| **Vídeo** | Fotos de 1024 × 768 em sequência, até 4 por segundo com alguém na página Início e uma a cada 3 s sem ninguém. O ritmo real depende do Wi-Fi |
| **Economia** | Após 5 min sem mexer na página, volta ao ritmo lento. Com a página escondida, o painel para de buscar imagens |
| **Cartão microSD** | Uma foto em 5 MP a cada 30 min, em `/AAAA-MM-DD/HHMM.jpg` |
| **Espaço no cartão** | Com menos de 300 MB livres, apaga as fotos do dia mais antigo. Só mexe nos arquivos que a câmera criou |
| **Fotos pelo painel** | O painel deixa um pedido, e a câmera o recebe na resposta do envio seguinte, lê o cartão e devolve |
| **Visão noturna** | Com a luz da estufa apagada, a câmera retira o filtro IR-cut e deixa a imagem em preto e branco |

- **Consumo de dados:** assistir com o ritmo rápido pode passar de 1 GB por hora.
- **Posição da imagem:** a câmera fica montada de lado, e o painel gira a imagem 90° no sentido horário (`.eg-video`, `.eg-cheia img` e `.ft-foto img` no `app.css`). Os arquivos do cartão não são girados.
- **Acesso:** as imagens ficam em `hostinger/camera_dados/`, criada sozinha, protegida por `.htaccess` e com nomes que dependem da `API_KEY`. Só saem com login.

### Quando a transmissão cai

Firmware da câmera 1.5.0. O vigia conta o tempo sem resposta do site:

| Tempo | O que a câmera faz |
|---|---|
| 40 s | Religa o Wi-Fi |
| 2 min 30 s | Reinicia a placa (depois de 3 reinícios sem resultado, só a cada 30 min) |
| 3 min com o programa travado | O watchdog do chip reinicia a placa |

Se o site responde com erro (HTTP 500, 401...), a câmera não reinicia: continua tentando. Ao voltar de uma parada de 30 s ou mais, o motivo aparece em **Dispositivo → Atividade recente**. A cada minuto de transmissão, o monitor serial mostra uma linha `Rede:` com o tempo de envio, o sinal e a memória livre.

### Visão noturna

A câmera descobre se a luz está acesa por três caminhos, nesta ordem (controlador 2.17.0 e câmera 1.4.0):

| Ordem | Fonte | Quando é usada |
|---|---|---|
| 1 | **Rádio (ESP-NOW):** estado real do relé, direto do controlador, a cada 2 s e na hora da troca | Sempre que houver aviso nos últimos 15 s. Não depende da internet |
| 2 | **Site:** o mesmo estado, na resposta de cada foto | Sem rádio, com estado de até 30 s |
| 3 | **Horários** de acender e apagar, guardados na flash da câmera | Sem as duas anteriores. Precisa da hora certa (NTP) |

- Os itens 1 e 2 acompanham a luz manual e a troca de fase. O item 3 segue só o timer.
- Sem nenhuma fonte, a câmera fica no modo em que está (ao ligar, dia).
- O ESP-NOW usa o canal do Wi-Fi: as placas precisam estar na mesma rede e no mesmo ponto de acesso. Em rede mesh, cada placa pode cair num canal, e a câmera passa a usar o site.
- O monitor serial da câmera mostra a fonte em uso: `luz: fonte rádio (acesa)`.

---

## Clima por VPD

Roda no próprio ESP32, então continua funcionando sem internet. Você escolhe a fase no card **Clima por VPD** (Comandos), e o umidificador (relé 3) mantém o VPD **sempre dentro da faixa** dessa fase:

| Ponto | Onde fica | Floração (1,20–1,60) |
|---|---|---|
| Liga | 25% da largura da faixa abaixo do máximo | 1,50 |
| Desliga | 25% da largura acima do mínimo | 1,30 |
| Liga na hora | 10% abaixo do máximo, sem confirmação nem tempo mínimo | 1,56 |
| Desliga na hora | 10% acima do mínimo, respeitando só 1 min desde a última troca | 1,24 |

- **Contra o liga/desliga curto:** usa a média de 1 minuto sem os extremos (picos de névoa no sensor não contam), espera a condição se manter por 30 s e respeita o tempo mínimo ligado e desligado (padrão 3 min).
- **Segurança:** a trava de umidade e a falta de leitura do sensor desligam o umidificador na hora.
- **Trava de umidade por fase (firmware 2.15.0):** cada fase guarda a sua, ajustável em "Faixa e travas de segurança" com a fase escolhida. A germinação começa em **90%** (faixa de VPD 0,3–0,6 kPa, ar bem úmido); muda, vegetação e floração herdaram a trava única que já estava salva (migração `014`). Ao trocar de fase, o ESP32 recebe a trava da fase nova.
- **Só o umidificador age:** o aquecedor não participa deste controle (de dia é um relé manual; à noite tem a automação própria, abaixo). Por isso o clima consegue **baixar** o VPD, mas não subir: se o ar ficar úmido demais por conta própria, o VPD pode ficar abaixo do mínimo.
- **Faixa estreita, mais ciclos:** numa faixa de 0,16 kPa (cerca de 5% de umidade), o umidificador liga e desliga com mais frequência para não sair dela.
- Cada ação gera um evento `clima_leitura` com o VPD, a temperatura, a umidade e o motivo, que aparece no Relógio de eventos.

### Aquecedor noturno (firmware 2.10.0)

Automação separada, ligada pelo card **Aquecedor noturno** (Comandos). Também roda no ESP32 e vale só com a luz apagada **pelo timer** (apagar a luz à mão durante o dia não conta):

| Quando | O que faz | Floração (1,20–1,60) |
|---|---|---|
| A luz apaga | Liga o aquecedor (se o VPD já não estiver no alvo) | — |
| VPD chega em máximo − 0,20 kPa | Desliga | 1,40 |
| VPD abaixo do mínimo por 10 min seguidos | Liga de novo, até o mesmo alvo | abaixo de 1,20 |
| A luz acende | Desliga | — |

- **Segurança:** desliga na hora ao chegar na trava de temperatura (`travaTemp` do clima, ajustável em "Faixa e travas de segurança"; só religa 1 °C abaixo) ou sem leitura do sensor. Sem hora confiável (RTC parado e sem NTP), não age.
- Usa a faixa de VPD da fase escolhida no card do clima, mesmo com o clima do umidificador desativado, e a mesma média de 1 minuto.
- Um comando manual no aquecedor (painel ou OLED) pausa a automação.
- Motivos enviados em `clima_leitura` (alvo `Aquecedor`): `luz_apagou`, `alvo_noturno`, `abaixo_min`, `luz_acendeu`, `trava_temp`, `sem_sensor`.

### Atualização do firmware pelo painel (OTA, firmware 2.16.0)

A partir da 2.16.0, novas versões podem ser instaladas pela internet. **A primeira instalação da 2.16.0 ainda é pelo cabo USB**; as seguintes podem ser pelo painel.

1. Mude `FIRMWARE_VERSAO` no `main.cpp` e compile (`pio run`).
2. Na aba **Dispositivo** (só administradores), em **Atualizar firmware**, envie o arquivo `.pio/build/esp32-s3-devkitc-1/firmware.bin`.
3. Toque em **Instalar** e confirme. Em alguns segundos o ESP32 busca o pedido, baixa, grava e reinicia sozinho. O OLED mostra o andamento.

- **O que o servidor confere ao receber o arquivo:** que é uma imagem de aplicativo do ESP32-S3 (não o bootloader nem o `.bin` merged), que cabe na partição de 3,2 MB e que tem a marca deste projeto com a versão (`SDEMETRA_FIRMWARE_VERSAO=`). Instalar a mesma versão que já está rodando é recusado. Ficam guardados os 5 envios mais recentes.
- **Durante a atualização:** o controle (luz, clima, relés) continua funcionando; a entrada de água fecha. O ESP32 só grava se o tamanho e o MD5 baterem; se o download falhar, descarta e segue na versão atual.
- **Depois de reiniciar:** a versão nova só é confirmada depois da primeira resposta do servidor. Se ela travar ou reiniciar antes disso, o bootloader volta para a anterior (quando o bootloader do core tem rollback habilitado). A aba Dispositivo mostra "Firmware atualizado pelo painel", "Atualização falhou" ou "Atualização desfeita".
- **Arquivos:** os `.bin` ficam em `hostinger/firmware_ota/`, com nome aleatório e protegidos por `.htaccess`, porque o `secrets.h` vai compilado dentro deles. O ESP32 baixa por `firmware_baixar.php`, com o token.
- Comando `ota`, alvo `firmware`, valor `id;md5;versao`. Eventos `dispositivo`/`ota`: `ota_enviada`, `ota_pedida`, `ota_cancelada`, `ota_iniciada`, `ota_falhou:<motivo>`, `ota_instalada`, `ota_revertida`.

### Enchimento automático da caixa d'água (firmware 2.14.0)

O relé 7 (**Entrada de Água**, pino 35) comanda a válvula ou bomba que enche a caixa. Roda no ESP32, pelo sensor ultrassônico, mesmo sem internet. Liga e desliga pelo card **Caixa d'água · enchimento** (Comandos), onde também se ajustam os níveis:

| Quando | O que faz | Padrão |
|---|---|---|
| A caixa chega no **mínimo** | Abre a entrada de água | 30% (21 L) |
| A caixa chega no **máximo** | Fecha | 90% (63 L) |

- **Limites:** mínimo de 5% a 85%, máximo de 20% a 95%, com pelo menos 10 pontos entre os dois. O máximo para em 95% porque, acima disso, a água entra na zona cega do sensor e a leitura some.
- **Segurança (vale também com a entrada aberta à mão):** fecha ao chegar no máximo; fecha na hora e não abre sem leitura do sensor; se a caixa não subir **2 L a cada 10 min** com a água aberta (falta d'água, registro fechado, mangueira solta) ou se ficar aberta **60 min seguidos**, fecha e **pausa** a automação. Nesses dois casos o painel mostra o aviso e o Telegram avisa; reative pelo card depois de conferir.
- Ao ligar o ESP32, a entrada de água começa sempre **fechada**; quem abre é a automação, com o sensor já lendo.
- Um comando manual na entrada de água (painel ou OLED) pausa a automação, como nas outras.
- Comando `caixa_auto`, valor `ativa;min;max` (ex.: `1;30;90`), guardado na flash (NVS `caixa`). Se o ESP32 perder a memória, o servidor reenvia a última configuração.
- Origens dos registros do relé: `caixa_min`, `caixa_max`, `caixa_sem_leitura`, `caixa_sem_vazao`, `caixa_tempo`, `bloqueio_caixa`. Pausas: `pausa_painel`, `pausa_oled`, `trava_vazao`, `trava_tempo`.
- **Mudança de hardware na 2.14.0:** o relé 4 passou a ligar os dois exaustores (**Circulação de Ar**) e o relé 7 deixou de ser a saída de ar. A migração `013` renomeia o histórico do relé 4; os registros antigos da saída de ar aparecem como "Saída de Ar (antiga)".

---

## Painel ao vivo

Funciona só com a Hostinger, sem nenhuma configuração extra:

- **Estado a cada 5 s:** o ESP32 manda as leituras, a fase, o modo da luz e os relés para o `estado_atual.php`. O servidor guarda **só o último** (tabela `estado_atual`, uma linha), então o banco não cresce. O histórico continua com uma leitura a cada 20 s.
- **Painel a cada 5 s:** a atualização automática chama o `ao_vivo.php`, que devolve o status, o estado atual e os ids do que mudou. O painel só busca leituras novas ou eventos quando há algo novo. Uma mudança no ESP32 aparece no painel em até ~10 s (5 s em média), sem recarregar a página.
- **Offline rápido:** se o ESP32 parar de mandar o estado e o banco ficar 90 s sem leitura, o painel mostra **ESP32 sem dados** sem esperar o tempo de "Dispositivo sem dados".
- **Leve para o ESP32:** o envio usa a mesma conexão HTTPS, que fica aberta, numa tarefa no núcleo 0. Sensores, relés, OLED e clima por VPD não esperam a rede.

**Recuperação automática da conexão:** o Wi-Fi pode continuar conectado sem os dados chegarem ao servidor (roteador sem internet, DNS, comunicação travada). Por isso, o ESP32 vigia a última resposta do servidor:
- **3 min** sem resposta: derruba e reconecta o Wi-Fi (repete a cada 3 min);
- **10 min** sem resposta: reinicia o ESP32 (fase, luz e relés manuais voltam da memória);
- comunicação **travada por 2 min**: reinicia o ESP32.

Depois de 3 reinícios seguidos sem resposta (servidor fora do ar), ele só reinicia a cada 1 h. Com o Wi-Fi realmente fora do ar, ele só tenta reconectar, sem reiniciar. Cada recuperação aparece em **Dispositivo → Atividade recente**. A cada minuto, o monitor serial mostra uma linha "Rede:" com a última resposta do servidor e a memória livre, para diagnóstico.

**Depois de uma falta de energia:** o ESP32 guarda relés manuais, fase, horários de luz e o último estado da luz na **flash** (não depende de bateria), além da memória do relógio (RTC). Ao ligar, a luz começa como estava e é decidida pelo horário logo no início, sem esperar o Wi-Fi. Se o relógio parou por falta de bateria, a luz fica como estava até o NTP trazer a hora certa (no máximo 10 min). Mesmo assim, troque a bateria do módulo do relógio se o monitor serial mostrar "RTC parado (sem bateria?)": sem ela, ele perde a hora a cada queda de energia.

**Fase e horários de luz no painel depois de um reinício:** ao ligar, ele informa ao painel a fase e os horários que recuperou. Se forem diferentes do que está salvo no painel (memória zerada), o servidor reenvia os do painel em segundos, sem reiniciar a contagem de dias da fase.

Na atualização da versão anterior, a migração `009` cria a tabela e passa a "Atualização automática" de 1 min ou mais para 5 s. Dá para mudar em **Configurações**.

---

## Instalação

### 1. Servidor (Hostinger)
1. Crie um banco MySQL no hPanel e importe `hostinger/sql/schema.sql` no phpMyAdmin.
2. Copie `hostinger/config.example.php` para `config.php` e preencha o banco, a `API_KEY` e o login do administrador. Para gerar o hash da senha:
   `php -r "echo password_hash('SUA_SENHA', PASSWORD_DEFAULT), PHP_EOL;"`
3. Envie o conteúdo da pasta `hostinger/` para o `public_html`, **incluindo a pasta `sql/`**. O site precisa de **HTTPS**.
4. No hPanel → **Avançado → Cron Jobs**, crie um cron **a cada minuto**:
   `php /home/SEU_USUARIO/domains/SEU-DOMINIO/public_html/cron.php`
5. Entre com o administrador. Para liberar o cadastro de outras pessoas, gere um código de convite em **Configurações → Usuários**.
6. (Opcional) Para os avisos no Telegram, acrescente `const TELEGRAM_BOT_TOKEN = '...';` no `config.php` e conecte o chat em **Configurações → Notificações**.

**Atualizando de uma versão anterior:** guarde uma cópia do site, envie a pasta `hostinger/` inteira (sem trocar o seu `config.php`) e abra o painel uma vez. As migrações de `sql/migracoes/` são aplicadas sozinhas. Cada uma tem um `.down.sql` para desfazer pelo phpMyAdmin.

### 2. Firmware (ESP32-S3)
1. Copie `src/secrets.example.h` para `src/secrets.h`. Preencha o endereço do site e a mesma `API_KEY` do `config.php`. O Wi-Fi é opcional.
2. Abra o projeto no **VS Code + PlatformIO**, conecte a placa **pelo cabo USB** e clique em **Upload** (ambiente `esp32-s3-devkitc-1`).
3. **Vincule ao painel:**
   1. No painel, clique em **Dispositivo → Gerar token de vinculação**.
   2. Conecte o celular à rede **SmartDemetra-Setup** e abra **192.168.4.1**.
   3. Escolha a sua rede, confira o endereço do painel e cole o código.
   
   O ESP32 recebe um token próprio (`sd_hw_…`), e a partir daí a `API_KEY` deixa de ser aceita do controlador (a câmera continua usando). Sem Wi-Fi no `secrets.h`, o portal abre sozinho. Com Wi-Fi, segure o botão do OLED por 3 s ao ligar.

O firmware antigo continua funcionando com o painel novo, usando a `API_KEY`, até ser atualizado.

### Simulação (opcional)
Com `WOKWI_SIMULATION 1` e o SSID `Wokwi-GUEST` no `secrets.h`, o projeto roda no simulador [Wokwi](https://wokwi.com) pela extensão do VS Code. Os arquivos `diagram.json` e `wokwi.toml` já estão incluídos. No simulador, o portal Wi-Fi não abre.

### 3. Câmera (opcional)
1. Copie `esp32cam/include/secrets.example.h` para `esp32cam/include/secrets.h`. Preencha o Wi-Fi, o endereço do site e a mesma `API_KEY` do `config.php`.
2. Dentro de `esp32cam/`, rode `pio run -t upload` e abra o monitor serial (115200).
3. Confira se aparecem `PSRAM: ... (ok)` e `foto enviada ao site`. O selo **Ao vivo** surge na página Início.

A câmera continua usando a `API_KEY` mesmo depois de o controlador receber o token dele. As mensagens de erro mais comuns estão em [`esp32cam/README.md`](esp32cam/README.md).

---

## Referência técnica

<details>
<summary><b>Estrutura de pastas</b></summary>

```
├── src/
│   ├── main.cpp                 # firmware do controlador (v2.16.0)
│   └── secrets.example.h        # modelo de credenciais (copie para secrets.h)
├── esp32cam/                    # câmera (ESP32-S3 CAM), projeto PlatformIO separado
│   ├── src/main.cpp             # firmware da câmera (v1.3.4)
│   ├── include/secrets.example.h # modelo de credenciais da câmera
│   ├── platformio.ini
│   └── README.md                # instalação, ligações e solução de problemas
├── hostinger/                   # painel + API (vai para o public_html)
│   ├── index.php                # painel (todas as páginas)
│   ├── partials/                # cabeçalho, rodapé e o vídeo da estufa (estufa.php)
│   ├── estufa.js                # vídeo, leituras e aparelhos do Início
│   ├── camera_enviar.php        # a câmera envia cada quadro
│   ├── camera_ver.php           # o painel busca o quadro mais recente
│   ├── camera_comum.php         # funções da câmera (quadro, ritmo e chave)
│   ├── fotos.js                 # página Fotos da câmera
│   ├── cartao.php               # o painel pede listas e fotos do cartão
│   ├── cartao_enviar.php        # a câmera devolve o que foi pedido
│   ├── cartao_comum.php         # fila de pedidos e cópias das fotos
│   ├── manejo.php / manejo.js   # Calendário de manejo: produtos, registros, repetição e fases
│   ├── img/                     # símbolo da marca (logo.png), ícones do app e favicons
│   ├── fonts/                   # Demetra Display (só o nome Smart Demetra)
│   ├── login.php / logout.php   # acesso e cadastro
│   ├── auth.php                 # contas, "lembrar de mim", convite, CSRF, limite de tentativas
│   ├── usuarios.php             # senha e gestão de contas
│   ├── configuracoes.php        # preferências, faixas e status do timer
│   ├── ao_vivo.php              # atualização leve do painel (status, estado atual e ids do que mudou)
│   ├── estado_atual.php         # ESP32 manda o estado atual a cada 5 s (guarda só o último)
│   ├── fotoperiodo.php          # troca de fase (agora ou programada)
│   ├── dispositivo.php          # token do hardware, vinculação e atividade
│   ├── vincular.php             # ESP32 troca o código de vinculação pelo token
│   ├── notificacoes.php         # Telegram: conexão, teste e interruptores
│   ├── telegram.php             # envio, limite de 30 min e "normalizado"
│   ├── exportar_csv.php         # histórico em CSV
│   ├── cron.php                 # tarefas a cada minuto (linha de comando)
│   ├── migracoes.php            # funções comuns e atualização do banco
│   ├── api_comum.php            # início comum dos endpoints JSON (erros em JSON, config, login)
│   ├── dados.php / comandos.php
│   ├── enviar_comando.php / comandos_pendentes.php
│   ├── registrar_leitura.php / registrar_comando.php
│   ├── config.example.php       # modelo de configuração (copie para config.php)
│   └── sql/
│       ├── schema.sql           # instalação nova
│       └── migracoes/           # 002 a 015 (.up.sql automático, .down.sql manual)
├── docs/img/                    # imagens deste README e ícone
├── platformio.ini
└── diagram.json, wokwi.toml     # simulação Wokwi
```
</details>

<details>
<summary><b>Endpoints da API</b></summary>

| Arquivo | Acesso | Função |
|---|---|---|
| `index.php`, `configuracoes.php`, `usuarios.php`, `enviar_comando.php` | Sessão (login) | Painel, preferências, contas e envio de comandos |
| `fotoperiodo.php`, `notificacoes.php`, `exportar_csv.php` | Sessão | Troca de fase, Telegram e CSV |
| `manejo.php` | Sessão | Calendário de manejo: `GET ?mes=AAAA-MM` e ações `criar`, `alternar`, `remover`, `novo_produto`, `salvar_fase` e `limpar_fase` |
| `ao_vivo.php` | Sessão | Atualização leve: status, estado atual, última leitura e os ids mais recentes de leituras e eventos |
| `dispositivo.php` | Sessão (alterações só para admin) | Token do hardware, vinculação e atividade recente |
| `dados.php`, `comandos.php` | Sessão | Leituras para os gráficos e eventos (`dados.php?periodo=24h&desde=<id>` devolve só as leituras novas) |
| `registrar_leitura.php`, `registrar_comando.php`, `comandos_pendentes.php`, `estado_atual.php` | `X-API-Key` (token `sd_hw_` ou `API_KEY`) | Leituras, eventos, fila e estado atual do ESP32 |
| `camera_ver.php`, `cartao.php` | Sessão | Vídeo (espera até 5 s por um quadro novo) e fotos do cartão (`?pedido=dias`, `dia:AAAA-MM-DD` ou `foto:AAAA-MM-DD:HHMM`) |
| `camera_enviar.php`, `cartao_enviar.php` | `X-API-Key` (só `API_KEY`) | Quadros da câmera e respostas aos pedidos do cartão |
| `vincular.php` | Código de vinculação (uso único) | Entrega o token definitivo ao ESP32 |
| `cron.php` | Só linha de comando | Trocas programadas, offline, timer e resumo diário |

**Comandos aceitos na fila:**
- `rele`: ligado ou desligado.
- `modo_cultivo`: vegetativo ou floracao.
- `luz_manual`: auto, ligada ou desligada.
- `luz_duracao`: 15, 30, 60 ou 120 min.
- `acesso`: liberar.
- `fotoperiodo`: `HH:MM`, em passos de 15 min.
- `clima_vpd`: `ativa;fase;min;max;travaTemp;travaUmid;minLigado;minDesligado` (fase: 0 muda, 1 vegetação, 2 floração, 3 germinação [firmware 2.15]; tempos em minutos; a trava de umidade é a da fase). Exemplo: `1;2;1.20;1.60;28.0;60;3;3`. O formato antigo, sem os dois tempos, também é aceito. O `travaTemp` é mantido só por compatibilidade.
- `aquecedor_noturno` (alvo `aquecedor`): `1` ativa, `0` desativa.

**Token do ESP32:**
- Enquanto nenhum token for gerado, vale a `API_KEY` do `config.php` (modo compatível).
- Depois da vinculação ou de "Gerar novo", só o token `sd_hw_` é aceito do controlador. A câmera continua com a `API_KEY`.
- "Revogar" bloqueia os dois, e também a câmera.
</details>

<details>
<summary><b>Banco de dados</b></summary>

| Tabela | Conteúdo |
|---|---|
| `leituras_ambiente` | Leituras dos sensores + VPD e nível da caixa d'água (distância, litros e percentual) |
| `comandos_sistema` | Eventos do ESP32 e do painel (relés, timers, fases, alertas, avisos) |
| `comandos_pendentes` | Fila painel → ESP32 |
| `estado_atual` | Último estado enviado pelo ESP32 (a cada 5 s, uma linha só) |
| `configuracoes` | Horários de luz, fase e início do ciclo, faixas, Telegram e preferências |
| `trocas_fase` | Trocas de fase programadas |
| `manejo_produtos` / `manejo_registros` / `manejo_registro_produtos` | Calendário de manejo: produtos, aplicações (feitas e agendadas, com repetição) e produtos de cada aplicação |
| `manejo_fases` | Início e fim de cada fase do cultivo definidos no calendário |
| `dispositivos` | Firmware, sinal, último contato e hash do token do ESP32 |
| `notificacoes_estado` | Último aviso de cada tipo (limite de 30 min e "normalizado") |
| `usuarios` / `lembrar_tokens` | Contas e sessões "lembrar de mim" |
| `login_falhas` | Tentativas erradas (login, convite, senha e vinculação) |
| `migracoes_aplicadas` | Migrações já aplicadas |

Bancos de versões anteriores são atualizados sozinhos no primeiro acesso ao painel.
</details>

<details>
<summary><b>Memória do ESP32, hora e histórico local</b></summary>

- **Flash (NVS "estado"):** cópia de tudo o que vai para a memória do RTC (relés, modo, override, horários e duração da luz) e o último estado da luz. É de onde o ESP32 restaura ao ligar; a flash só é gravada quando o valor muda.
- **Memória do RTC DS1307** (reserva; só se mantém com a bateria do módulo):
  - bytes 0–7: relés, modo e override da luz (marcador `0xA6`; a memória gravada por firmware anterior à 2.6.3 é convertida sozinha para a nova posição do umidificador e da irrigação);
  - bytes 8–12: horários de início da luz;
  - bytes 13–14: duração do modo manual.
  
  A trava nunca volta ligada depois de um reinício.
- **Memória NVS:** rede Wi-Fi, endereço do painel e token `sd_hw_` salvos pelo portal. Esses valores têm prioridade sobre o `secrets.h`. A configuração do clima por VPD (fase, faixa, trava e tempos mínimos) também fica salva e volta ao ligar.
- **Hora:** NTP (`pool.ntp.org`, `time.google.com`, `a.st1.ntp.br`, `time.windows.com`), com o RTC como reserva. Fuso UTC−3.
- **Watchdog:** se o `loop()` parar por mais de 15 s (ex.: barramento I2C travado), o ESP32 reinicia e avisa em Dispositivo → Atividade recente.
- **Prazos:** todos os tempos com `millis()` usam a diferença com sinal, que continua certa quando o contador volta a zero (a cada 49,7 dias).
</details>

<details>
<summary><b>Dependências</b></summary>

- **Firmware da câmera:** só o que já vem com o Arduino para ESP32 (câmera, Wi-Fi, HTTPS e cartão SD).
- **Firmware do controlador** (instaladas pelo PlatformIO): Adafruit GFX, Adafruit SSD1306, RTClib, DHT sensor library, Adafruit NeoPixel, Adafruit SHT4x, ArduinoJson 7 e WiFiManager.
- **Painel:** Chart.js e Lucide (ícones), carregados via CDN.
- **Servidor:** PHP 8 com PDO MySQL e cURL (para o Telegram).
</details>

<details>
<summary><b>Limitações conhecidas</b></summary>

- **Atualização pelo painel (OTA):** vale só para o controlador. A câmera é gravada pelo cabo USB.
- **Vídeo:** é uma sequência de fotos, sem som e sem gravação contínua. No cartão ficam só as fotos de 30 em 30 minutos.
- **Visão noturna:** a troca do filtro IR-cut ainda não foi testada com o hardware montado.
- **"Esqueci a senha" por e-mail:** não existe. O administrador gera uma senha temporária.
- **Irrigação automática:** não implementada. A irrigação é ligada manualmente (painel ou OLED) e só é bloqueada pela proteção da caixa d'água.
- **Clima por VPD só baixa o VPD:** de dia não há desumidificador nem aquecimento automático para subir o VPD quando o ar fica úmido demais. À noite, o aquecedor noturno cobre esse caso.
</details>

---

Uso pessoal/educacional. Adapte livremente ao seu cultivo.
