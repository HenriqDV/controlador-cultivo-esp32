# Câmera da estufa (ESP32-S3 CAM N16R8 + OV5640)

Manda as imagens de dentro da estufa para a página **Início** do painel.

1. Copie `include/secrets.example.h` para `include/secrets.h` e preencha o Wi-Fi, o endereço do painel e a `API_KEY` (a mesma do `hostinger/config.php`).
2. Nesta pasta, rode `pio run -t upload` e abra o monitor serial (115200).
3. Abra a página Início. O selo **Ao vivo** aparece quando a primeira imagem chega.

**Ritmo:** com alguém na página Início, a câmera envia até 4 imagens por segundo (`INTERVALO_ASSISTINDO_MS`). Sem ninguém, envia uma a cada 3 s. O ritmo real depende do Wi-Fi e da internet.

**Cartão SD:** uma foto a cada 30 min em `/AAAA-MM-DD/HHMM.jpg`. Com menos de 300 MB livres, apaga as fotos do dia mais antigo. Só mexe nas pastas `AAAA-MM-DD` e nos arquivos `HHMM.jpg` que ela mesma criou. As fotos podem ser vistas e baixadas no painel, em **Fotos da câmera**.

**Modo noturno:** segue a luz da estufa, informada pelo controlador (firmware 2.17.0 ou mais novo) direto por rádio. Se o rádio parar, usa o site e depois os horários salvos. Detalhes no [README principal](../README.md#visão-noturna).

## Se algo falhar

| Monitor serial | O que fazer |
|---|---|
| `PSRAM: ... (NÃO DETECTADA)` | Confira `-DBOARD_HAS_PSRAM` e `memory_type = qio_opi` no `platformio.ini` e apague a pasta `.pio` antes de gravar de novo. `mode:DIO` no boot é normal. |
| `cam_hal: FB-OVF` repetindo | A foto não coube na memória: veja se a linha `PSRAM` mostra `(ok)`. |
| `falha ao iniciar câmera` | Confira o cabo flat e os pinos no começo do `main.cpp`. |
| `luz: fonte site` ou `horários` o tempo todo | O aviso por rádio não chega: confira se o controlador está na versão 2.17.0 e se as duas placas usam o mesmo Wi-Fi (mesmo nome e mesmo ponto de acesso). |
| `luz: fonte nenhuma` | Ainda não recebeu nada do controlador nem do site. Fica no modo dia. |
| `envio falhou: HTTP 401` | A `API_KEY` é diferente da do `config.php`, ou o acesso foi revogado em Dispositivo. |
| `envio falhou: HTTP 404` | `camera_enviar.php` não está no `public_html`. |
| `envio falhou: HTTP 500` | O PHP não conseguiu gravar na pasta `camera_dados/`. |

Na compilação, `ar.exe: ... .cpp.o: No such file or directory` costuma ser outro programa (OneDrive, antivírus ou o VS Code compilando ao mesmo tempo) mexendo na pasta `.pio`. Feche o VS Code, apague `.pio` e rode `pio run -j 1 -t upload`. Se repetir, mova o projeto para fora do OneDrive.
