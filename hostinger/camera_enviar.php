<?php
declare(strict_types=1);

require __DIR__ . '/api_comum.php';
require __DIR__ . '/cartao_comum.php';

// Recebe um quadro da câmera (firmware esp32cam/): corpo = JPEG, cabeçalhos X-API-Key e X-Camera-Noite.
// Responde { ok, assistindo, pedido?, luz?, luz_idade?, acende?, apaga? }
// (pedido: o que o painel quer do cartão, ver cartao_comum.php; os demais: ver camera_luz()).
// assistindo: com alguém olhando o Início, a câmera manda um quadro atrás do outro;
// sem ninguém, um a cada 3 s.

// Luz da estufa para o modo noturno da câmera (firmware 1.4.0+). É a reserva do aviso direto por rádio:
//   luz (0/1) e luz_idade (s): relé da luz no último estado enviado pelo controlador;
//   acende / apaga: horários da fase atual, em minutos desde a meia-noite.
// Campos sem informação não são enviados. Uma falha aqui nunca impede o envio da foto.
function camera_luz(): array
{
    $luz = [];
    $fase = null;
    try {
        $linha = db()->query(
            'SELECT dados, TIMESTAMPDIFF(SECOND, recebido_em, NOW()) AS segundos FROM estado_atual WHERE id = 1'
        )->fetch();
        $estado = $linha ? json_decode((string) $linha['dados'], true) : null;
        if (is_array($estado)) {
            $fase = $estado['modo_cultivo'] ?? null;
            if (isset($estado['reles']['Luz'])) {
                $luz['luz'] = $estado['reles']['Luz'] ? 1 : 0;
                $luz['luz_idade'] = max(0, (int) $linha['segundos']);
            }
        }
    } catch (Throwable $e) {
        // migração 009 ainda não aplicada: seguem só os horários
    }

    try {
        $fase = in_array($fase, FASES, true) ? $fase : fase_confirmada();
        if ($fase !== null) {
            // Vale o horário que o controlador informou estar usando; sem isso, o salvo no painel.
            $stmt = db()->prepare("SELECT valor FROM comandos_sistema WHERE tipo = 'fotoperiodo' AND alvo = ? ORDER BY id DESC LIMIT 1");
            $stmt->execute([$fase]);
            $inicio = (string) $stmt->fetchColumn();
            if (!horario_fotoperiodo_valido($inicio)) {
                $inicio = (string) ler_configuracoes()['fotoperiodo_' . $fase . '_inicio'];
            }
            if (horario_fotoperiodo_valido($inicio)) {
                [$h, $m] = array_map('intval', explode(':', $inicio));
                $horasLuz = $fase === 'floracao' ? 12 : 18; // durações fixas do firmware
                $luz['acende'] = $h * 60 + $m;
                $luz['apaga'] = ($luz['acende'] + $horasLuz * 60) % 1440;
            }
        }
    } catch (Throwable $e) {
        // sem horários nesta resposta: a câmera usa os que já tem
    }
    return $luz;
}

// Transmissão que voltou depois de CAMERA_QUEDA_SEG ou mais sem foto: registra em Dispositivo -> Atividade recente.
// A duração é medida aqui; o motivo vem da câmera (firmware 1.5.0+), em X-Camera-Queda: "causa;codigo;sinal;reiniciou".
const CAMERA_QUEDA_SEG = 30;

function camera_registrar_queda(?array $anterior): void
{
    $seg = $anterior === null ? 0 : intdiv(camera_agora_ms() - $anterior['id'], 1000);
    if ($seg < CAMERA_QUEDA_SEG) {
        return;
    }
    $queda = (string) ($_SERVER['HTTP_X_CAMERA_QUEDA'] ?? '');
    if (!preg_match('/^[a-z]{1,10};-?\d{1,4};-?\d{1,3};[01]$/D', $queda)) {
        $queda = 'desconhecida;0;0;0';
    }
    registrar_evento_painel('dispositivo', 'camera', 'camera_voltou:' . $seg . ';' . $queda, 'camera');
}

exigir_camera();

if (($_SERVER['REQUEST_METHOD'] ?? '') !== 'POST') {
    responder(['ok' => false, 'erro' => 'use_post'], 405);
}
if ((int) ($_SERVER['CONTENT_LENGTH'] ?? 0) > CAMERA_TAMANHO_MAX) {
    responder(['ok' => false, 'erro' => 'imagem_grande'], 413);
}

try {
    $jpeg = (string) file_get_contents('php://input', false, null, 0, CAMERA_TAMANHO_MAX + 1);
    $esperado = (int) ($_SERVER['CONTENT_LENGTH'] ?? 0);
    $completa = $esperado === 0 || strlen($jpeg) === $esperado;
    $info = $completa && strlen($jpeg) <= CAMERA_TAMANHO_MAX ? @getimagesizefromstring($jpeg) : false;
    if ($info === false || $info[2] !== IMAGETYPE_JPEG) {
        responder(['ok' => false, 'erro' => 'jpeg_invalido'], 400);
    }
    $anterior = camera_ler(false);
    camera_gravar($jpeg, ($_SERVER['HTTP_X_CAMERA_NOITE'] ?? '0') === '1');
    camera_guardar_versao((string) ($_SERVER['HTTP_X_CAMERA_VERSAO'] ?? ''));
    $resposta = ['ok' => true, 'assistindo' => camera_assistindo()];
    // Com o aviso direto do controlador funcionando, a câmera dispensa estes campos (menos consultas por foto).
    if (($_SERVER['HTTP_X_CAMERA_LUZ'] ?? '') !== 'radio') {
        $resposta += camera_luz();
    }
    try {
        camera_registrar_queda($anterior);
    } catch (Throwable $e) {
        error_log('camera_registrar_queda: ' . $e->getMessage()); // o registro nunca impede o vídeo
    }
    $pedido = cartao_proximo();
    if ($pedido !== null) {
        $resposta['pedido'] = $pedido;
    }
    responder($resposta);
} catch (Throwable $e) {
    responder(['ok' => false, 'erro' => 'falha_ao_gravar_imagem', 'detalhe' => $e->getMessage()], 500);
}
