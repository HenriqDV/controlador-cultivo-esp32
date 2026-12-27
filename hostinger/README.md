# Hostinger — dashboard e API do Cultivo

Conteúdo a ser enviado para o `public_html` do domínio
(`https://powderblue-rhinoceros-609254.hostingersite.com`). A descrição completa
do projeto está no `README.md` da raiz.

## Arquivos

| Arquivo | Acesso | Função |
|---|---|---|
| `index.php` | Sessão | Dashboard (Início com o vídeo da estufa, Calendário de manejo, Relógio de eventos, Fotoperíodo, Comandos, Caixa d'água, Histórico, Fotos da câmera, Dispositivo, Configurações) |
| `login.php` / `logout.php` | — | Login, cadastro (com código de convite), esqueci a senha, sair |
| `auth.php` | — | Contas, "Lembrar de mim", código de convite e CSRF |
| `usuarios.php` | Sessão | Alterar senha; admin: contas, redefinir senha, convite |
| `config.example.php` | — | Modelo do `config.php` (credenciais do banco, API key e login) |
| `migracoes.php` | — | Cria a tabela `configuracoes` e a coluna `vpd` automaticamente |
| `configuracoes.php` | Sessão | Preferências do painel e status do fotoperíodo confirmado pelo ESP32 |
| `enviar_comando.php` | Sessão | Grava comandos do dashboard na fila `comandos_pendentes` |
| `exportar_csv.php` | Sessão | Histórico em CSV (`?periodo=24h\|7d\|30d`; `;` e vírgula decimal) |
| `dados.php` | Sessão | Leituras para os gráficos (`?periodo=24h\|7d\|30d`; no 24h, `&desde=<id>` devolve só as novas) |
| `comandos.php` | Sessão | Eventos executados + modo de cultivo atual |
| `inicio_resumo.php` | Sessão | Página Início: períodos ligados de cada relé nas últimas 24 h e litros da caixa por hora em 7 dias (consumo e autonomia) |
| `comandos_pendentes.php` | `X-API-Key` (token `sd_hw_` ou API_KEY) | ESP32 busca os comandos da fila |
| `registrar_leitura.php` | `X-API-Key` (token `sd_hw_` ou API_KEY) | ESP32 envia leituras (o VPD é calculado aqui) |
| `registrar_comando.php` | `X-API-Key` (token `sd_hw_` ou API_KEY) | ESP32 envia eventos executados |
| `ao_vivo.php` | Sessão | Atualização leve do painel: status, estado atual, última leitura e ids mais recentes de leituras e eventos |
| `estado_atual.php` | `X-API-Key` (token `sd_hw_` ou API_KEY) | ESP32 manda o estado atual a cada 5 s (guarda só o último, para o painel ao vivo) |
| `dispositivo.php` | Sessão (alterações: admin) | Token do hardware, token de vinculação e atividade recente |
| `vincular.php` | Pública (código de uso único) | ESP32 troca o token de vinculação pelo token definitivo |
| `manejo.php` | Sessão | Calendário de manejo: produtos, aplicações (feitas e agendadas, com repetição) e fases do cultivo (`GET ?mes=AAAA-MM`) |
| `manejo.js` | Pública | Aba Calendário (calendário, registros e fases) |
| `estufa.js` | Pública | Início: vídeo da câmera, leituras e estado real dos aparelhos |
| `camera_enviar.php` | `X-API-Key` (API_KEY) | A câmera (`esp32cam/`) envia cada quadro; a resposta diz se há alguém assistindo |
| `camera_ver.php` | Sessão | Quadro mais recente da câmera; espera até 5 s por um novo |
| `cartao.php` | Sessão | Fotos do cartão da câmera: listas e imagem. Só leitura |
| `cartao_enviar.php` | `X-API-Key` (API_KEY) | A câmera devolve o que o painel pediu do cartão |
| `cartao_comum.php` | — | Fila de pedidos do cartão e cópias das últimas 100 fotos abertas |
| `fotos.js` | Pública | Página Fotos da câmera |
| `camera_comum.php` | — | Funções das duas anteriores. O último quadro fica em `camera_dados/`, criada sozinha |
| `fotoperiodo.php` | Sessão | Troca de fase: ativar agora, programar para uma data, cancelar |
| `cron.php` | Só linha de comando | Trocas de fase programadas e avisos do Telegram, incluindo o lembrete de manejo às 08:00 (cron a cada minuto) |
| `notificacoes.php` | Sessão | Vínculo do Telegram, mensagem de teste e interruptores dos avisos |
| `img/` | Pública | Símbolo da marca (`logo.png`, arquivo mestre 256 × 256 do manual de identidade), favicon e ícones do app (PNG 32, 180, 192 e 512) |
| `fonts/` | Pública | `DemetraDisplay-Regular.otf`, fonte exclusiva do nome Smart Demetra (o resto da interface usa Plus Jakarta Sans) |
| `telegram.php` | — | Envio pelo bot, limite de 1 aviso a cada 30 min e "normalizado" |
| `sql/schema.sql` | — | Estrutura do banco (instalação nova) |
| `sql/migracoes/` | — | Mudanças de banco numeradas: `.up.sql` aplica sozinho, `.down.sql` desfaz (rodar no phpMyAdmin) |
| `partials/` | — | Cabeçalho e rodapé comuns do painel e o vídeo da estufa (`estufa.php`) |

## Instalação

1. No hPanel, crie um banco MySQL e importe `sql/schema.sql` pelo phpMyAdmin.
2. Copie `config.example.php` para `config.php` e preencha `API_KEY`, `DB_*`,
   `WEB_LOGIN_USUARIO` e `WEB_LOGIN_SENHA_HASH`. A `API_KEY` deve ser a mesma de
   `SECRET_HOSTINGER_API_KEY` no `secrets.h` do firmware.
3. Envie o conteúdo desta pasta para o `public_html`, **incluindo a pasta `sql/`** (o site precisa de HTTPS).
4. Entre com o admin do `config.php`. Para liberar o cadastro de outras contas,
   gere o código de convite em Configurações → Usuários.
5. No hPanel → **Avançado → Cron Jobs**, crie um cron **a cada minuto** com o comando
   `php /home/SEU_USUARIO/domains/SEU-DOMINIO/public_html/cron.php`.
   Ele executa as trocas de fase programadas no Fotoperíodo. Sem o cron, só a troca
   programada deixa de funcionar ("Ativar agora" funciona normalmente).
6. (Opcional) Telegram: crie um bot no **@BotFather**, coloque o token no `config.php`
   (`const TELEGRAM_BOT_TOKEN = '...';`) e, no painel, vá em Configurações →
   Notificações → **Conectar**. Abra o link no celular e toque em Iniciar. O offline,
   o timer sem confirmação e o resumo das 08:00 dependem do cron do passo 5.
O banco: numa instalação nova, o `schema.sql` já cria tudo. Num banco de versão
anterior, basta abrir o painel uma vez: `migracoes.php` cria a tabela
`configuracoes` e a coluna `vpd`, e `auth.php` cria `usuarios` e `lembrar_tokens`.

O admin do `config.php` vira uma conta no banco no primeiro acesso (Etapa 6). Para
recuperar o acesso, gere um hash novo e troque `WEB_LOGIN_SENHA_HASH`: ele passa a
valer no próximo login e encerra as sessões abertas. A tabela antiga
`login_tentativas` deixou de ser usada e pode ser apagada.

Token do ESP32 (Etapa 7): enquanto nenhum token for gerado, vale a `API_KEY` do
`config.php` (firmware antigo). Ao vincular o dispositivo ou gerar um token em
**Dispositivo**, só o token `sd_hw_` passa a ser aceito; "Revogar" bloqueia os dois.
A câmera (`esp32cam/`) sempre usa a `API_KEY`, que continua valendo só para ela.

Não apague `migracoes.php` nem `auth.php`: além das migrações, eles têm funções
usadas pelas outras páginas.

O `config.php` fica fora do git. O histórico completo de leituras e eventos fica
no MySQL; o ESP32 guarda localmente só os últimos 7 dias.
