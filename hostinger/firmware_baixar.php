<?php
declare(strict_types=1);

// ESP32 (X-API-Key): baixa o firmware pedido pelo comando "ota" (firmware 2.16.0).
//   GET ?id=N -> o .bin (application/octet-stream, com Content-Length e X-MD5)
// O arquivo fica em firmware_ota/, que o servidor web não entrega direto (.htaccess).
require __DIR__ . '/api_comum.php';

exigir_dispositivo(); // token do hardware ou API_KEY (modo legado)

try {
    $stmt = db()->prepare('SELECT arquivo, tamanho, md5 FROM firmware_ota WHERE id = ?');
    $stmt->execute([(int) ($_GET['id'] ?? 0)]);
    $fw = $stmt->fetch();
    $caminho = $fw && preg_match('/^[a-f0-9]{40}\.bin$/', (string) $fw['arquivo']) ? __DIR__ . '/firmware_ota/' . $fw['arquivo'] : null;
    if ($caminho === null || !is_file($caminho) || filesize($caminho) !== (int) $fw['tamanho']) {
        responder(['ok' => false, 'erro' => 'nao_encontrado'], 404);
    }
} catch (Throwable $e) {
    error_log('firmware_baixar.php: ' . $e->getMessage());
    responder(['ok' => false, 'erro' => 'falha_ao_buscar_firmware'], 500);
}

// Resposta binária: descarta o buffer de saída do api_comum.php e troca os cabeçalhos JSON.
// Sem compressão: o ESP32 precisa do Content-Length para gravar a partição.
@ini_set('zlib.output_compression', 'Off');
if (function_exists('apache_setenv')) {
    @apache_setenv('no-gzip', '1');
}
header('Content-Encoding: identity');
while (ob_get_level() > 0) {
    ob_end_clean();
}
header_remove('Content-Type');
header('Content-Type: application/octet-stream');
header('Content-Length: ' . (int) $fw['tamanho']);
header('X-MD5: ' . $fw['md5']);
header('Cache-Control: no-store');
set_time_limit(300);
readfile($caminho);
exit;
