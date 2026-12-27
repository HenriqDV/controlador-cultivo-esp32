<?php
declare(strict_types=1);

// Fotos do cartão microSD da câmera, sob demanda. A câmera fica atrás do roteador, então é ela que
// procura o site: o painel deixa um pedido na fila (cartao.php), a câmera o recebe na resposta do
// próximo envio (camera_enviar.php), lê o cartão e devolve o resultado (cartao_enviar.php).
// Só leitura: não existe pedido para apagar ou alterar nada no cartão.
// Pedidos: "dias" | "dia:AAAA-MM-DD" | "foto:AAAA-MM-DD:HHMM".

require_once __DIR__ . '/camera_comum.php';

const CARTAO_PEDIDO_SEG = 60;       // pedido sem resposta por esse tempo sai da fila
const CARTAO_LISTA_SEG = 60;        // validade das listas; a foto não muda, então fica guardada
const CARTAO_FOTOS_GUARDADAS = 100; // cópias no site; as mais antigas saem (no cartão nada muda)

function cartao_tipo(string $pedido): ?string
{
    if ($pedido === 'dias') {
        return 'dias';
    }
    if (preg_match('/^dia:\d{4}-\d{2}-\d{2}$/D', $pedido)) {
        return 'dia';
    }
    return preg_match('/^foto:\d{4}-\d{2}-\d{2}:\d{4}$/D', $pedido) ? 'foto' : null;
}

function cartao_arquivo(string $pedido): string
{
    return camera_arquivo((cartao_tipo($pedido) === 'foto' ? 'cartaofoto_' : 'cartaolista_') . str_replace(':', '_', $pedido));
}

// Altera a fila com trava, já sem os pedidos vencidos. Fila: pedido => hora em que entrou.
function cartao_fila(?callable $alterar = null): array
{
    $f = fopen(camera_arquivo('cartaofila'), 'c+');
    if ($f === false) {
        throw new RuntimeException('sem permissão para gravar em camera_dados');
    }
    try {
        flock($f, LOCK_EX);
        $fila = json_decode((string) stream_get_contents($f), true);
        $fila = array_filter(is_array($fila) ? $fila : [], fn($em) => time() - (int) $em <= CARTAO_PEDIDO_SEG);
        if ($alterar !== null) {
            $fila = $alterar($fila);
            ftruncate($f, 0);
            rewind($f);
            fwrite($f, (string) json_encode((object) $fila));
            fflush($f);
        }
        return $fila;
    } finally {
        fclose($f);
    }
}

function cartao_pedir(string $pedido): void
{
    cartao_fila(function (array $fila) use ($pedido): array {
        if (!isset($fila[$pedido]) && count($fila) < 20) {
            $fila[$pedido] = time();
        }
        return $fila;
    });
}

function cartao_cancelar(string $pedido): void
{
    cartao_fila(function (array $fila) use ($pedido): array {
        unset($fila[$pedido]);
        return $fila;
    });
}

// Pedido mais antigo da fila, para a câmera.
function cartao_proximo(): ?string
{
    if (!is_file(camera_arquivo('cartaofila'))) {
        return null;
    }
    $pedido = array_key_first(cartao_fila());
    return $pedido === null ? null : (string) $pedido;
}

function cartao_guardar(string $pedido, string $dados): void
{
    $destino = cartao_arquivo($pedido);
    $temp = $destino . '.' . bin2hex(random_bytes(4));
    if (file_put_contents($temp, $dados) !== strlen($dados) || !rename($temp, $destino)) {
        @unlink($temp);
        throw new RuntimeException('sem permissão para gravar em camera_dados');
    }
    if (cartao_tipo($pedido) !== 'foto') {
        return;
    }
    $fotos = glob(__DIR__ . '/camera_dados/cartaofoto_*.bin') ?: [];
    if (count($fotos) > CARTAO_FOTOS_GUARDADAS) {
        usort($fotos, fn($a, $b) => (int) @filemtime($a) <=> (int) @filemtime($b));
        foreach (array_slice($fotos, 0, count($fotos) - CARTAO_FOTOS_GUARDADAS) as $velha) {
            @unlink($velha);
        }
    }
}

// Erro contado pela câmera (sem cartão, foto apagada...), entregue uma vez ao painel.
function cartao_guardar_erro(string $pedido, string $erro): void
{
    file_put_contents(cartao_arquivo($pedido) . '.erro', $erro, LOCK_EX);
}

function cartao_ler_erro(string $pedido): ?string
{
    $arquivo = cartao_arquivo($pedido) . '.erro';
    if (!is_file($arquivo)) {
        return null;
    }
    $erro = time() - (int) filemtime($arquivo) <= CARTAO_PEDIDO_SEG ? (string) file_get_contents($arquivo) : null;
    @unlink($arquivo);
    return $erro;
}
