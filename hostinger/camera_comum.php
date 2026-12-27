<?php
declare(strict_types=1);

// Câmera da estufa: funções comuns de camera_enviar.php (ESP32-S3 CAM) e camera_ver.php (painel).
// Só o último quadro fica guardado, em um arquivo substituído de uma vez (rename), sem passar pelo banco.
// Formato do arquivo: 13 dígitos (hora do recebimento em ms, que também é o número do quadro),
// 1 dígito (1 = modo noite) e o JPEG.

const CAMERA_CABECALHO = 14;
const CAMERA_TAMANHO_MAX = 2 * 1024 * 1024;
const CAMERA_ASSISTINDO_SEG = 12; // sem pedido do painel por esse tempo: ninguém está assistindo

function camera_agora_ms(): int
{
    return (int) floor(microtime(true) * 1000);
}

// Pasta criada no primeiro envio. O .htaccess bloqueia o acesso direto e o nome do arquivo
// depende da API_KEY, então a imagem só sai pelo camera_ver.php, com login.
function camera_arquivo(string $nome): string
{
    $pasta = __DIR__ . '/camera_dados';
    if (!is_dir($pasta)) {
        @mkdir($pasta, 0755, true);
    }
    if (!is_file($pasta . '/.htaccess')) {
        @file_put_contents($pasta . '/.htaccess', "Require all denied\n");
    }
    return $pasta . '/' . $nome . '_' . substr(hash_hmac('sha256', $nome, API_KEY), 0, 24) . '.bin';
}

// Lê só o começo do arquivo: ['id' => ms, 'noite' => bool] ou null se nenhum quadro chegou ainda.
function camera_cabecalho(string $dados): ?array
{
    if (!preg_match('/^(\d{13})([01])/', $dados, $m)) {
        return null;
    }
    return ['id' => (int) $m[1], 'noite' => $m[2] === '1'];
}

function camera_ler(bool $comImagem): ?array
{
    $arquivo = camera_arquivo('quadro');
    if (!is_file($arquivo)) {
        clearstatcache(true, $arquivo);
        return null;
    }
    $dados = $comImagem ? file_get_contents($arquivo) : file_get_contents($arquivo, false, null, 0, CAMERA_CABECALHO);
    $quadro = camera_cabecalho((string) $dados);
    if ($quadro !== null && $comImagem) {
        $quadro['jpeg'] = substr((string) $dados, CAMERA_CABECALHO);
    }
    return $quadro;
}

function camera_gravar(string $jpeg, bool $noite): void
{
    $destino = camera_arquivo('quadro');
    $temp = $destino . '.' . bin2hex(random_bytes(4));
    $conteudo = sprintf('%013d', camera_agora_ms()) . ($noite ? '1' : '0') . $jpeg;
    if (file_put_contents($temp, $conteudo) !== strlen($conteudo) || !rename($temp, $destino)) {
        @unlink($temp);
        throw new RuntimeException('sem permissão para gravar em camera_dados');
    }
}

// O painel avisa que está assistindo; a câmera lê isso na resposta de cada envio e acelera.
function camera_marcar_assistindo(): void
{
    file_put_contents(camera_arquivo('assistindo'), (string) time(), LOCK_EX);
}

function camera_assistindo(): bool
{
    $arquivo = camera_arquivo('assistindo');
    return is_file($arquivo) && time() - (int) file_get_contents($arquivo) <= CAMERA_ASSISTINDO_SEG;
}

// Versão do firmware da câmera (a partir da 1.3.1 ela informa; antes disso fica vazia).
function camera_guardar_versao(string $versao): void
{
    $versao = preg_match('/^[\d.]{1,12}$/D', $versao) ? $versao : '';
    if (camera_versao() !== $versao) {
        file_put_contents(camera_arquivo('versao'), $versao, LOCK_EX);
    }
}

// null: o camera_enviar.php novo ainda não recebeu nenhum envio.
function camera_versao(): ?string
{
    $arquivo = camera_arquivo('versao');
    return is_file($arquivo) ? (string) file_get_contents($arquivo) : null;
}

// A câmera usa a API_KEY. Diferente de exigir_dispositivo(), ela continua valendo depois que o
// controlador principal recebe o token sd_hw_ (que é só dele). "Revogar" em Dispositivo bloqueia também a câmera.
function exigir_camera(): void
{
    $chave = (string) ($_SERVER['HTTP_X_API_KEY'] ?? '');
    $ok = $chave !== '' && hash_equals(API_KEY, $chave);
    if ($ok) {
        try {
            $ok = db()->query('SELECT token_estado FROM dispositivos WHERE id = 1')->fetchColumn() !== 'revogado';
        } catch (Throwable $e) {
            // banco sem a migração 006: vale só a API_KEY
        }
    }
    if (!$ok) {
        responder(['ok' => false, 'erro' => 'unauthorized'], 401);
    }
}
