<?php
declare(strict_types=1);

require __DIR__ . '/api_comum.php';

// Atualização remota do firmware (OTA), aba Dispositivo. Sessão; envio e instalação só para administradores.
//   GET                                   -> { atual, arquivos, pendente, eventos, limite_bytes }
//   POST corpo binário (.bin)             -> { arquivo }   cabeçalhos: Content-Type: application/octet-stream,
//                                            X-Firmware-Nome: nome do arquivo (o cabeçalho próprio também
//                                            impede que outro site envie o arquivo com a sessão do usuário)
//   POST {acao:'instalar', id}            -> enfileira o comando "ota" (valor "id;md5;versao") para o ESP32
//   POST {acao:'cancelar'}                -> desiste do pedido ainda não entregue ao ESP32
//   POST {acao:'remover', id}             -> apaga o arquivo
// O ESP32 baixa o arquivo em firmware_baixar.php e informa o resultado em eventos "dispositivo"/"ota".
require_login_api();
garantir_schema_v2();

const FIRMWARE_PASTA = __DIR__ . '/firmware_ota';
// Partição de aplicativo da tabela default_8MB.csv (esp32-s3-devkitc-1): 0x330000 bytes.
const FIRMWARE_MAX_BYTES = 0x330000;
const FIRMWARE_MIN_BYTES = 100 * 1024;
const FIRMWARE_GUARDAR = 5;            // arquivos mantidos; os mais antigos são apagados
const ESP_CHIP_ID_ESP32S3 = 9;         // esp_image_header_t.chip_id
const ESP_APP_DESC_MAGIC = 0xABCD5432; // esp_app_desc_t.magic_word, no byte 32 da imagem de aplicativo
const FIRMWARE_MARCA_REGEX = '/SDEMETRA_FIRMWARE_VERSAO=(\d{1,3}\.\d{1,3}\.\d{1,3});/';

function firmware_pasta_pronta(): void
{
    if (!is_dir(FIRMWARE_PASTA) && !mkdir(FIRMWARE_PASTA, 0750, true) && !is_dir(FIRMWARE_PASTA)) {
        throw new RuntimeException('não foi possível criar a pasta firmware_ota/');
    }
    // Garante a proteção mesmo se a pasta tiver sido criada sem o .htaccess do projeto.
    $ht = FIRMWARE_PASTA . '/.htaccess';
    if (!is_file($ht)) {
        file_put_contents($ht, "<IfModule mod_authz_core.c>\n  Require all denied\n</IfModule>\n<IfModule !mod_authz_core.c>\n  Order allow,deny\n  Deny from all\n</IfModule>\n");
    }
}

// Confere o .bin: imagem de aplicativo do ESP32-S3 com a marca deste projeto. Devolve a versão ou o erro.
function firmware_validar(string $bin, ?string &$erro): ?string
{
    $erro = null;
    $tam = strlen($bin);
    if ($tam < FIRMWARE_MIN_BYTES) {
        $erro = 'Arquivo pequeno demais para um firmware.';
    } elseif ($tam > FIRMWARE_MAX_BYTES) {
        $erro = 'Arquivo maior que a partição do ESP32 (' . round(FIRMWARE_MAX_BYTES / 1048576, 1) . ' MB).';
    } elseif (ord($bin[0]) !== 0xE9) {
        $erro = 'Não é um firmware do ESP32. Envie o firmware.bin (não o bootloader, as partições nem o merged).';
    } elseif (unpack('v', substr($bin, 12, 2))[1] !== ESP_CHIP_ID_ESP32S3) {
        $erro = 'Este firmware foi compilado para outro chip, não para o ESP32-S3.';
    } elseif (unpack('V', substr($bin, 32, 4))[1] !== ESP_APP_DESC_MAGIC) {
        // Só a imagem de aplicativo tem o esp_app_desc logo depois dos cabeçalhos; o bootloader e o
        // .bin "merged" (bootloader + partições + aplicativo) não, e gravá-los na partição quebraria o boot.
        $erro = 'Este é o bootloader ou o .bin completo (merged). Envie só o firmware.bin.';
    } elseif (!preg_match(FIRMWARE_MARCA_REGEX, $bin, $m)) {
        $erro = 'Não é um firmware deste projeto (a partir da versão 2.16.0).';
    } else {
        return $m[1];
    }
    return null;
}

function firmware_versao_atual(): ?string
{
    $v = db()->query('SELECT firmware_versao FROM dispositivos WHERE id = 1')->fetchColumn();
    return $v === false || $v === null ? null : (string) $v;
}

function firmware_estado(): array
{
    $disp = db()->query('SELECT firmware_versao, ultimo_contato FROM dispositivos WHERE id = 1')->fetch() ?: [];
    $arquivos = db()->query('SELECT id, versao, tamanho, md5, enviado_por, criado_em FROM firmware_ota ORDER BY id DESC')->fetchAll();
    $pendente = db()->query("SELECT valor, usuario, criado_em, status FROM comandos_pendentes WHERE tipo = 'ota' ORDER BY id DESC LIMIT 1")->fetch() ?: null;
    if ($pendente && $pendente['status'] !== 'pendente') {
        $pendente = null; // já entregue: o andamento vem pelos eventos do ESP32
    }
    $eventos = db()->query(
        "SELECT valor, COALESCE(dispositivo_timestamp, criado_em) AS quando FROM comandos_sistema
         WHERE tipo = 'dispositivo' AND alvo = 'ota' ORDER BY id DESC LIMIT 6"
    )->fetchAll();
    return [
        'ok' => true,
        'admin' => auth_eh_admin(),
        'atual' => ['versao' => $disp['firmware_versao'] ?? null, 'ultimo_contato' => $disp['ultimo_contato'] ?? null],
        'arquivos' => array_map(static fn (array $a): array => [
            'id' => (int) $a['id'], 'versao' => $a['versao'], 'tamanho' => (int) $a['tamanho'],
            'md5' => $a['md5'], 'enviado_por' => $a['enviado_por'], 'criado_em' => $a['criado_em'],
        ], $arquivos),
        'pendente' => $pendente ? ['versao' => explode(';', (string) $pendente['valor'])[2] ?? '', 'usuario' => $pendente['usuario'], 'criado_em' => $pendente['criado_em']] : null,
        'eventos' => $eventos,
        'limite_bytes' => FIRMWARE_MAX_BYTES,
    ];
}

function firmware_apagar(int $id): void
{
    $stmt = db()->prepare('SELECT arquivo FROM firmware_ota WHERE id = ?');
    $stmt->execute([$id]);
    $arquivo = $stmt->fetchColumn();
    if ($arquivo !== false && preg_match('/^[a-f0-9]{40}\.bin$/', (string) $arquivo)) {
        @unlink(FIRMWARE_PASTA . '/' . $arquivo);
    }
    db()->prepare('DELETE FROM firmware_ota WHERE id = ?')->execute([$id]);
}

$usuario = (string) ($_SESSION['usuario'] ?? 'painel');

try {
    if ($_SERVER['REQUEST_METHOD'] !== 'POST') {
        responder(firmware_estado());
    }
    if (!auth_eh_admin()) {
        responder(['ok' => false, 'erro' => 'somente_admin', 'detalhe' => 'Só administradores podem atualizar o firmware.'], 403);
    }

    $tipoConteudo = strtolower((string) ($_SERVER['CONTENT_TYPE'] ?? ''));
    if (str_starts_with($tipoConteudo, 'application/octet-stream')) {
        // ---------- envio do .bin ----------
        $nome = trim((string) ($_SERVER['HTTP_X_FIRMWARE_NOME'] ?? ''));
        if ($nome === '') {
            responder(['ok' => false, 'erro' => 'cabecalho_ausente'], 400);
        }
        $bin = (string) file_get_contents('php://input', false, null, 0, FIRMWARE_MAX_BYTES + 1);
        $versao = firmware_validar($bin, $erro);
        if ($versao === null) {
            responder(['ok' => false, 'erro' => 'firmware_invalido', 'detalhe' => $erro], 422);
        }
        firmware_pasta_pronta();
        $arquivo = bin2hex(random_bytes(20)) . '.bin';
        if (file_put_contents(FIRMWARE_PASTA . '/' . $arquivo, $bin, LOCK_EX) !== strlen($bin)) {
            responder(['ok' => false, 'erro' => 'falha_ao_gravar', 'detalhe' => 'Não foi possível gravar o arquivo no servidor.'], 500);
        }
        db()->prepare('INSERT INTO firmware_ota (versao, arquivo, tamanho, md5, sha256, enviado_por) VALUES (?, ?, ?, ?, ?, ?)')
            ->execute([$versao, $arquivo, strlen($bin), md5($bin), hash('sha256', $bin), substr($usuario, 0, 40)]);
        $id = (int) db()->lastInsertId();
        // Mantém só os mais recentes.
        $antigos = db()->query('SELECT id FROM firmware_ota ORDER BY id DESC LIMIT 100 OFFSET ' . FIRMWARE_GUARDAR)->fetchAll(PDO::FETCH_COLUMN);
        foreach ($antigos as $idAntigo) {
            firmware_apagar((int) $idAntigo);
        }
        registrar_evento_painel('dispositivo', 'ota', 'ota_enviada:' . $versao, substr($usuario, 0, 40));
        responder(array_merge(firmware_estado(), ['arquivo' => ['id' => $id, 'versao' => $versao, 'nome' => mb_substr($nome, 0, 80)]]));
    }

    $data = read_json_body();
    $acao = (string) ($data['acao'] ?? '');

    if ($acao === 'instalar') {
        $stmt = db()->prepare('SELECT id, versao, md5 FROM firmware_ota WHERE id = ?');
        $stmt->execute([(int) ($data['id'] ?? 0)]);
        $fw = $stmt->fetch();
        if (!$fw) {
            responder(['ok' => false, 'erro' => 'nao_encontrado', 'detalhe' => 'Arquivo não encontrado.'], 404);
        }
        if (firmware_versao_atual() === $fw['versao']) {
            responder(['ok' => false, 'erro' => 'mesma_versao', 'detalhe' => 'O ESP32 já está na versão ' . $fw['versao'] . '.'], 422);
        }
        db()->prepare("DELETE FROM comandos_pendentes WHERE tipo = 'ota' AND status = 'pendente'")->execute();
        db()->prepare("INSERT INTO comandos_pendentes (tipo, alvo, valor, usuario) VALUES ('ota', 'firmware', ?, ?)")
            ->execute([$fw['id'] . ';' . $fw['md5'] . ';' . $fw['versao'], substr($usuario, 0, 40)]);
        registrar_evento_painel('dispositivo', 'ota', 'ota_pedida:' . $fw['versao'], substr($usuario, 0, 40));
        responder(firmware_estado());
    }

    if ($acao === 'cancelar') {
        $n = db()->exec("DELETE FROM comandos_pendentes WHERE tipo = 'ota' AND status = 'pendente'");
        if ($n > 0) {
            registrar_evento_painel('dispositivo', 'ota', 'ota_cancelada', substr($usuario, 0, 40));
        }
        responder(firmware_estado());
    }

    if ($acao === 'remover') {
        firmware_apagar((int) ($data['id'] ?? 0));
        responder(firmware_estado());
    }

    responder(['ok' => false, 'erro' => 'acao_invalida'], 400);
} catch (Throwable $e) {
    error_log('firmware.php: ' . $e->getMessage());
    responder(['ok' => false, 'erro' => 'falha_firmware', 'detalhe' => $e->getMessage()], 500);
}
