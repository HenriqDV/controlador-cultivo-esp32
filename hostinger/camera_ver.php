<?php
declare(strict_types=1);

require __DIR__ . '/api_comum.php';
require __DIR__ . '/camera_comum.php';

// Quadro mais recente da câmera para o painel (sessão).
//   GET ?desde=<número do último quadro recebido>&vivo=1
// Espera até 5 s por um quadro novo e responde o JPEG com X-Quadro (número), X-Idade-Ms e X-Noite.
// Sem quadro novo: 204 (com X-Idade-Ms, se já houve algum quadro).
// vivo=1 avisa a câmera que há alguém assistindo.
require_login_api();
session_write_close(); // a espera não pode travar os outros pedidos da mesma sessão

const ESPERA_MAX_MS = 5000;
const CAMERA_PARADA_MS = 15000; // quadro mais velho que isso: responde na hora, sem ocupar o servidor

try {
    $desde = (int) ($_GET['desde'] ?? 0);
    if (($_GET['vivo'] ?? '') === '1') {
        camera_marcar_assistindo();
    }

    $inicio = camera_agora_ms();
    while (true) {
        $quadro = camera_ler(false);
        $idade = $quadro === null ? null : max(0, camera_agora_ms() - $quadro['id']);
        if ($quadro !== null && $quadro['id'] !== $desde) {
            $quadro = camera_ler(true) ?? $quadro;
            break;
        }
        if ($idade === null || $idade > CAMERA_PARADA_MS || camera_agora_ms() - $inicio >= ESPERA_MAX_MS) {
            break;
        }
        usleep(100000);
    }

    if (ob_get_length()) {
        ob_clean();
    }
    if ($quadro !== null) {
        header('X-Quadro: ' . $quadro['id']);
        header('X-Idade-Ms: ' . max(0, camera_agora_ms() - $quadro['id']));
        header('X-Noite: ' . ($quadro['noite'] ? '1' : '0'));
    }
    if (!isset($quadro['jpeg'])) {
        http_response_code(204);
        exit;
    }
    header('Content-Type: image/jpeg');
    header('Content-Length: ' . strlen($quadro['jpeg']));
    echo $quadro['jpeg'];
} catch (Throwable $e) {
    responder(['ok' => false, 'erro' => 'falha_camera', 'detalhe' => $e->getMessage()], 500);
}
