<?php
declare(strict_types=1);

require __DIR__ . '/api_comum.php';
require __DIR__ . '/cartao_comum.php';

// Fotos do cartão da câmera para o painel (sessão).
//   GET ?pedido=dias | dia:AAAA-MM-DD   -> { ok, itens } (&atualizar=1 ignora a lista guardada)
//   GET ?pedido=foto:AAAA-MM-DD:HHMM    -> { ok, pronto: true } quando a foto já está no site
//   GET ?pedido=foto:...&ver=1          -> o JPEG (&baixar=1 baixa com nome)
// Enquanto a câmera não responde: 202 { ok, aguardando: true } e o painel pergunta de novo.
require_login_api();
session_write_close();

$pedido = (string) ($_GET['pedido'] ?? '');
$tipo = cartao_tipo($pedido);
if ($tipo === null) {
    responder(['ok' => false, 'erro' => 'pedido_invalido'], 400);
}

try {
    $arquivo = cartao_arquivo($pedido);
    $existe = is_file($arquivo);

    if (isset($_GET['ver'])) {
        $jpeg = $tipo === 'foto' && $existe ? file_get_contents($arquivo) : false;
        if ($jpeg === false) {
            responder(['ok' => false, 'erro' => 'foto_nao_carregada'], 404);
        }
        if (ob_get_length()) {
            ob_clean();
        }
        header('Content-Type: image/jpeg');
        header('Cache-Control: private, max-age=86400');
        header('Content-Length: ' . strlen($jpeg));
        if (isset($_GET['baixar'])) {
            header('Content-Disposition: attachment; filename="estufa_' . str_replace(':', '_', substr($pedido, 5)) . '.jpg"');
        }
        echo $jpeg;
        exit;
    }

    if ($existe && ($tipo === 'foto' || (!isset($_GET['atualizar']) && time() - (int) filemtime($arquivo) <= CARTAO_LISTA_SEG))) {
        responder($tipo === 'foto' ? ['ok' => true, 'pronto' => true]
            : ['ok' => true, 'itens' => json_decode((string) file_get_contents($arquivo), true)['itens'] ?? []]);
    }
    if (isset($_GET['atualizar']) && $existe && $tipo !== 'foto') {
        @unlink($arquivo);
    }
    $erro = cartao_ler_erro($pedido);
    if ($erro !== null) {
        responder(['ok' => false, 'erro' => $erro], 409);
    }
    $quadro = camera_ler(false);
    $parada = $quadro === null || camera_agora_ms() - $quadro['id'] > 30000;
    // Câmera enviando imagens, mas sem saber atender pedidos do cartão: diz logo o motivo.
    $versao = camera_versao();
    if (!$parada && $versao === null) {
        responder(['ok' => false, 'erro' => 'site_desatualizado'], 409);
    }
    if (!$parada && $versao === '') {
        responder(['ok' => false, 'erro' => 'firmware_antigo'], 409);
    }
    cartao_pedir($pedido);
    camera_marcar_assistindo(); // a câmera acelera e pega o pedido logo
    responder(['ok' => true, 'aguardando' => true, 'camera_parada' => $parada], 202);
} catch (Throwable $e) {
    responder(['ok' => false, 'erro' => 'falha_cartao', 'detalhe' => $e->getMessage()], 500);
}
