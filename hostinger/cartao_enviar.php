<?php
declare(strict_types=1);

require __DIR__ . '/api_comum.php';
require __DIR__ . '/cartao_comum.php';

// A câmera devolve aqui o resultado de um pedido do cartão. Cabeçalhos: X-API-Key e X-Pedido.
// Corpo: o JPEG da foto ou um JSON: {"itens":[...]} para as listas, {"erro":"..."} se não deu certo.
exigir_camera();

$pedido = (string) ($_SERVER['HTTP_X_PEDIDO'] ?? '');
$tipo = cartao_tipo($pedido);
if (($_SERVER['REQUEST_METHOD'] ?? '') !== 'POST' || $tipo === null) {
    responder(['ok' => false, 'erro' => 'pedido_invalido'], 400);
}

try {
    // Só aceita o que o painel pediu e ainda está na fila.
    if (!isset(cartao_fila()[$pedido])) {
        responder(['ok' => true, 'ignorado' => true]);
    }
    $corpo = (string) file_get_contents('php://input', false, null, 0, CAMERA_TAMANHO_MAX + 1);
    $esperado = (int) ($_SERVER['CONTENT_LENGTH'] ?? 0);
    if (strlen($corpo) > CAMERA_TAMANHO_MAX || ($esperado > 0 && strlen($corpo) !== $esperado)) {
        responder(['ok' => false, 'erro' => 'corpo_incompleto'], 400);
    }

    $json = json_decode($corpo, true);
    if (is_array($json) && isset($json['erro'])) {
        $erro = preg_match('/^[a-z_]{1,30}$/D', (string) $json['erro']) ? $json['erro'] : 'falha';
        cartao_guardar_erro($pedido, $erro);
    } elseif ($tipo === 'foto') {
        $info = @getimagesizefromstring($corpo);
        if ($info === false || $info[2] !== IMAGETYPE_JPEG) {
            cartao_guardar_erro($pedido, 'foto_danificada');
        } else {
            cartao_guardar($pedido, $corpo);
        }
    } else {
        $modelo = $tipo === 'dias' ? '/^\d{4}-\d{2}-\d{2}$/D' : '/^\d{4}$/D';
        $itens = array_values(array_unique(array_filter(
            is_array($json['itens'] ?? null) ? $json['itens'] : [],
            fn($i) => is_string($i) && preg_match($modelo, $i)
        )));
        sort($itens, SORT_STRING);
        cartao_guardar($pedido, (string) json_encode(['itens' => $itens]));
    }
    cartao_cancelar($pedido);
    responder(['ok' => true]);
} catch (Throwable $e) {
    responder(['ok' => false, 'erro' => 'falha_cartao', 'detalhe' => $e->getMessage()], 500);
}
