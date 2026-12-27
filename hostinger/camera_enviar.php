<?php
declare(strict_types=1);

require __DIR__ . '/api_comum.php';
require __DIR__ . '/cartao_comum.php';

// Recebe um quadro da câmera (firmware esp32cam/): corpo = JPEG, cabeçalhos X-API-Key e X-Camera-Noite.
// Responde { ok, assistindo, pedido? } (pedido: o que o painel quer do cartão, ver cartao_comum.php).
// assistindo: com alguém olhando o Início, a câmera manda um quadro atrás do outro;
// sem ninguém, um a cada 3 s.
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
    camera_gravar($jpeg, ($_SERVER['HTTP_X_CAMERA_NOITE'] ?? '0') === '1');
    camera_guardar_versao((string) ($_SERVER['HTTP_X_CAMERA_VERSAO'] ?? ''));
    $resposta = ['ok' => true, 'assistindo' => camera_assistindo()];
    $pedido = cartao_proximo();
    if ($pedido !== null) {
        $resposta['pedido'] = $pedido;
    }
    responder($resposta);
} catch (Throwable $e) {
    responder(['ok' => false, 'erro' => 'falha_ao_gravar_imagem', 'detalhe' => $e->getMessage()], 500);
}
