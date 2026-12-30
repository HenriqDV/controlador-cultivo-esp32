<?php
declare(strict_types=1);

// Migração automática v2: tabela configuracoes + coluna vpd (com backfill), e depois as
// migrações versionadas de sql/migracoes/ (NNN_nome.up.sql; desfazer com NNN_nome.down.sql).
// Requer config.php carregado.

// VPD (kPa), mesma fórmula do firmware.
const SQL_FORMULA_VPD = '(0.6108 * EXP((17.27 * temp_interna) / (temp_interna + 237.3)) * (1 - umid_interna / 100))';

// Opções de "Atualização automática" do painel, em segundos. A atualização é leve
// (ao_vivo.php), então 5 e 10 s não pesam no servidor. Padrão 5 s: o ESP32 manda o
// estado atual a cada 5 s.
const INTERVALOS_ATUALIZACAO = ['5', '10', '30', '60', '120', '300', '600'];

// Padrões e whitelist das configurações.
const CONFIG_PADRAO = [
    // Fotoperíodo: alterado só via fila de comandos.
    'fotoperiodo_vegetativo_inicio' => '16:00',
    'fotoperiodo_floracao_inicio' => '19:00',
    // Preferências do painel.
    'nome_cultivo' => 'Smart Demetra',
    'pagina_inicial' => 'inicio',
    'intervalo_atualizacao_seg' => '5',
    'periodo_padrao_historico' => '24h',
    'solo_ideal_min' => '50',
    'solo_ideal_max' => '60',
    'temp_alerta_min' => '18',
    'temp_alerta_max' => '30',
    'umid_alerta_min' => '40',
    'umid_alerta_max' => '70',
    'vpd_vegetativo_min' => '0.8',
    'vpd_vegetativo_max' => '1.2',
    'vpd_floracao_min' => '1.2',
    'vpd_floracao_max' => '1.6',
    // Clima por VPD: faixas da germinação e da muda (vegetação e floração usam as faixas acima) e travas.
    // Germinação bem úmida: VPD 0,3–0,6 kPa (≈ 81–90% de umidade a 25 °C).
    'vpd_germinacao_min' => '0.3',
    'vpd_germinacao_max' => '0.6',
    'vpd_muda_min' => '0.4',
    'vpd_muda_max' => '0.8',
    'clima_trava_temp' => '28',
    'clima_trava_umid' => '60',  // antiga trava única; hoje só o valor de partida das travas por fase (migração 014)
    // Trava do umidificador por fase: ele nunca passa desta umidade na fase em uso.
    'clima_trava_umid_germinacao' => '90',
    'clima_trava_umid_muda' => '60',
    'clima_trava_umid_vegetativo' => '60',
    'clima_trava_umid_floracao' => '60',
    'clima_min_ligado' => '3',      // minutos que cada aparelho fica ligado no mínimo
    'clima_min_desligado' => '3',   // minutos que fica desligado no mínimo (e acomodação entre os dois)
    // Caixa d'água: alerta abaixo deste percentual da capacidade (70 L).
    'agua_alerta_min' => '20',
    'dispositivo_sem_dados_min' => '5',
    'luz_manual_min' => '30',
];

// Marcador do banco já conferido: guarda a lista de migrações aplicadas (e o banco usado).
// Enquanto não chegar migração nova, as requisições pulam a conferência do banco, que antes
// rodava em toda chamada (o ESP32 faz cerca de uma por segundo). Para forçar a conferência,
// apague o arquivo sql/.schema_ok.
const ARQUIVO_SCHEMA_OK = __DIR__ . '/sql/.schema_ok';

function assinatura_schema(): string
{
    $arquivos = array_map('basename', glob(__DIR__ . '/sql/migracoes/*.up.sql') ?: []);
    sort($arquivos, SORT_STRING);
    return hash('sha256', DB_HOST . '|' . DB_NAME . '|' . implode(',', $arquivos));
}

function garantir_schema_v2(): bool
{
    static $ok = null;
    if ($ok !== null) {
        return $ok;
    }

    $assinatura = assinatura_schema();
    if (@file_get_contents(ARQUIVO_SCHEMA_OK) === $assinatura) {
        return $ok = true;
    }

    try {
        $pdo = db();
        $pdo->exec(
            'CREATE TABLE IF NOT EXISTS configuracoes (
                chave VARCHAR(60) PRIMARY KEY,
                valor VARCHAR(255) NOT NULL,
                atualizado_em TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP
            ) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci'
        );

        $temColuna = $pdo->query("SHOW COLUMNS FROM leituras_ambiente LIKE 'vpd'")->fetch();
        if (!$temColuna) {
            $pdo->exec('ALTER TABLE leituras_ambiente ADD COLUMN vpd DECIMAL(4,2) NULL AFTER solo_percentual');
            $pdo->exec(
                'UPDATE leituras_ambiente SET vpd = ' . SQL_FORMULA_VPD . '
                 WHERE vpd IS NULL AND temp_interna IS NOT NULL AND umid_interna IS NOT NULL'
            );
        }
        aplicar_migracoes_versionadas($pdo);
        $ok = true;
        @file_put_contents(ARQUIVO_SCHEMA_OK, $assinatura, LOCK_EX); // sem permissão de escrita: só fica mais lento
    } catch (Throwable $e) {
        error_log('garantir_schema_v2: ' . $e->getMessage());
        $ok = false;
    }

    return $ok;
}

function calcular_vpd(?float $tempC, ?float $umid): ?float
{
    if ($tempC === null || $umid === null) {
        return null;
    }
    $svp = 0.6108 * exp((17.27 * $tempC) / ($tempC + 237.3));
    $vpd = $svp * (1 - $umid / 100);
    return round(max(0.0, min(99.0, $vpd)), 2);
}

function ler_configuracoes(): array
{
    $config = CONFIG_PADRAO;
    if (!garantir_schema_v2()) {
        return $config;
    }
    $linhas = db()->query('SELECT chave, valor FROM configuracoes')->fetchAll();
    foreach ($linhas as $l) {
        if (array_key_exists($l['chave'], $config)) {
            $config[$l['chave']] = $l['valor'];
        }
    }
    return $config;
}

function salvar_configuracao(string $chave, string $valor): void
{
    $stmt = db()->prepare(
        'INSERT INTO configuracoes (chave, valor) VALUES (?, ?)
         ON DUPLICATE KEY UPDATE valor = VALUES(valor)'
    );
    $stmt->execute([$chave, $valor]);
}

// "HH:MM" em passos de 15 min.
function horario_fotoperiodo_valido(string $v): bool
{
    return (bool) preg_match('/^([01]\d|2[0-3]):(00|15|30|45)$/', $v);
}

// Solo sem valor (null) nas 3 últimas leituras = sensor sem leitura. O firmware 2.7.0 (sensor capacitivo v1.2)
// manda null quando o sensor está solto ou sem alimentação; 0% passou a ser solo seco de verdade.
// Registra em comandos_sistema (tipo 'alerta', alvo 'Solo') só na mudança de estado: 'sem_leitura' ou 'normalizado'.
function verificar_sensor_solo(?string $timestamp): void
{
    // Janela de 4 min (antes: 3 últimas leituras, que com leituras a cada 20 s viraram só 1 min).
    $ultimas = db()->query('SELECT solo_percentual FROM leituras_ambiente WHERE criado_em >= NOW() - INTERVAL 4 MINUTE ORDER BY id DESC LIMIT 30')->fetchAll(PDO::FETCH_COLUMN);
    if (count($ultimas) < 3) {
        return;
    }
    $semLeitura = true;
    foreach ($ultimas as $v) {
        if ($v !== null) {
            $semLeitura = false;
            break;
        }
    }
    $stmt = db()->prepare("SELECT valor FROM comandos_sistema WHERE tipo = 'alerta' AND alvo = 'Solo' ORDER BY id DESC LIMIT 1");
    $stmt->execute();
    $ultimoEstado = $stmt->fetchColumn();
    $emAlerta = $ultimoEstado === 'sem_leitura';

    if ($semLeitura !== $emAlerta) {
        db()->prepare("INSERT INTO comandos_sistema (dispositivo_timestamp, tipo, alvo, valor, origem) VALUES (?, 'alerta', 'Solo', ?, 'servidor')")
            ->execute([$timestamp, $semLeitura ? 'sem_leitura' : 'normalizado']);
    }
}

// Aplica, em ordem, as migrações sql/migracoes/*.up.sql ainda não registradas em
// migracoes_aplicadas. Objeto já existente (tabela/coluna/índice) conta como aplicado.
function aplicar_migracoes_versionadas(PDO $pdo): void
{
    $pdo->exec(
        'CREATE TABLE IF NOT EXISTS migracoes_aplicadas (
            versao VARCHAR(60) PRIMARY KEY,
            aplicada_em TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP
        ) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci'
    );
    $feitas = $pdo->query('SELECT versao FROM migracoes_aplicadas')->fetchAll(PDO::FETCH_COLUMN);
    $arquivos = glob(__DIR__ . '/sql/migracoes/*.up.sql') ?: [];
    sort($arquivos, SORT_STRING);
    foreach ($arquivos as $arquivo) {
        $versao = basename($arquivo, '.up.sql');
        if (in_array($versao, $feitas, true)) {
            continue;
        }
        foreach (dividir_sql((string) file_get_contents($arquivo)) as $sql) {
            try {
                $pdo->exec($sql);
            } catch (PDOException $e) {
                // 1050 tabela, 1060 coluna, 1061 índice já existem; 1091 já removido.
                if (!in_array((int) ($e->errorInfo[1] ?? 0), [1050, 1060, 1061, 1091], true)) {
                    throw $e;
                }
            }
        }
        $pdo->prepare('INSERT INTO migracoes_aplicadas (versao) VALUES (?)')->execute([$versao]);
    }
}

// Divide um arquivo .sql em comandos (ignora linhas de comentário "--").
function dividir_sql(string $conteudo): array
{
    $linhas = array_filter(preg_split('/\R/', $conteudo), static fn ($l) => !preg_match('/^\s*--/', $l));
    return array_values(array_filter(array_map('trim', explode(';', implode("\n", $linhas))), static fn ($c) => $c !== ''));
}

// Atualiza o status do dispositivo a cada leitura. Campos opcionais (firmware novo):
// firmware, rssi, uptime, mac, modelo. Firmware antigo só atualiza ultimo_contato.
function registrar_contato_dispositivo(array $data): void
{
    $txt = static function (string $chave, string $regex) use ($data): ?string {
        $v = isset($data[$chave]) && is_scalar($data[$chave]) ? trim((string) $data[$chave]) : '';
        return ($v !== '' && preg_match($regex, $v)) ? $v : null;
    };
    $int = static function (string $chave, int $min, int $max) use ($data): ?int {
        if (!isset($data[$chave]) || !is_numeric($data[$chave])) {
            return null;
        }
        $v = (int) $data[$chave];
        return ($v >= $min && $v <= $max) ? $v : null;
    };
    $antes = db()->query('SELECT firmware_versao, uptime_seg, TIMESTAMPDIFF(SECOND, ultimo_contato, NOW()) AS sem_contato FROM dispositivos WHERE id = 1')->fetch() ?: [];
    $firmware = $txt('firmware', '/^[0-9A-Za-z._-]{1,20}$/');
    $uptime = $int('uptime', 0, 4294967295);
    db()->prepare(
        'UPDATE dispositivos SET ultimo_contato = NOW(),
            firmware_versao = COALESCE(?, firmware_versao),
            wifi_rssi = COALESCE(?, wifi_rssi),
            uptime_seg = COALESCE(?, uptime_seg),
            mac = COALESCE(?, mac),
            modelo = COALESCE(?, modelo)
         WHERE id = 1'
    )->execute([
        $firmware,
        $int('rssi', -120, 0),
        $uptime,
        $txt('mac', '/^([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}$/'),
        $txt('modelo', '/^[0-9A-Za-z ._-]{1,40}$/'),
    ]);

    // Atividade recente: volta depois de um período sem dados, reinício e troca de firmware.
    $semContato = isset($antes['sem_contato']) ? (int) $antes['sem_contato'] : null;
    $limite = (int) ler_configuracoes()['dispositivo_sem_dados_min'] * 60;
    if ($semContato !== null && $semContato > $limite) {
        registrar_evento_painel('dispositivo', 'conexao', 'reconectado:' . $semContato, 'servidor');
    } elseif ($uptime !== null && isset($antes['uptime_seg']) && $antes['uptime_seg'] !== null && $uptime + 5 < (int) $antes['uptime_seg']) {
        registrar_evento_painel('dispositivo', 'conexao', 'reiniciou', 'servidor');
    }
    if ($firmware !== null && !empty($antes['firmware_versao']) && $antes['firmware_versao'] !== $firmware) {
        registrar_evento_painel('dispositivo', 'firmware', 'firmware:v' . ltrim($antes['firmware_versao'], 'v') . '>v' . ltrim($firmware, 'v'), 'esp32');
    }
}

// ---------------- Ciclo de cultivo (Etapa 4) ----------------
// Datas do painel no horário de Brasília (o mesmo do firmware), independente do fuso do servidor.
const FUSO_PAINEL = 'America/Sao_Paulo';
const FASES = ['vegetativo', 'floracao'];

function agora_local(): DateTimeImmutable
{
    return new DateTimeImmutable('now', new DateTimeZone(FUSO_PAINEL));
}

function ler_chave(string $chave): ?string
{
    $stmt = db()->prepare('SELECT valor FROM configuracoes WHERE chave = ?');
    $stmt->execute([$chave]);
    $v = $stmt->fetchColumn();
    return $v === false ? null : (string) $v;
}

// Fase em uso no ESP32: último evento modo_cultivo confirmado pelo dispositivo.
function fase_confirmada(): ?string
{
    $v = db()->query("SELECT valor FROM comandos_sistema WHERE tipo = 'modo_cultivo' ORDER BY id DESC LIMIT 1")->fetchColumn();
    return in_array($v, FASES, true) ? $v : null;
}

function registrar_inicio_fase(string $fase, ?DateTimeImmutable $quando = null): void
{
    salvar_configuracao('fase_atual', $fase);
    salvar_configuracao('fase_iniciada_em', ($quando ?? agora_local())->format('Y-m-d H:i:s'));
}

// Sem fase_iniciada_em salva: usa o início da sequência atual de eventos modo_cultivo.
function deduzir_inicio_fase(string $fase): ?string
{
    $eventos = db()->query(
        "SELECT valor, COALESCE(dispositivo_timestamp, criado_em) AS quando FROM comandos_sistema
         WHERE tipo = 'modo_cultivo' ORDER BY id DESC LIMIT 500"
    )->fetchAll();
    $inicio = null;
    foreach ($eventos as $e) {
        if ($e['valor'] !== $fase) {
            break;
        }
        $inicio = $e['quando'];
    }
    return $inicio;
}

// Fase ativa, início e dia do ciclo (dia 1 = dia da troca) + troca programada pendente.
// fase = a que o ESP32 confirmou; fase_iniciada_em = última troca (painel, programada ou OLED).
function ciclo_atual(): array
{
    $fase = fase_confirmada() ?? ler_chave('fase_atual') ?? 'vegetativo';
    $iniciada = ler_chave('fase_iniciada_em');
    if ($iniciada === null) {
        $iniciada = deduzir_inicio_fase($fase);
        if ($iniciada !== null) {
            salvar_configuracao('fase_atual', $fase);
            salvar_configuracao('fase_iniciada_em', $iniciada);
        }
    }
    $dia = null;
    if ($iniciada !== null) {
        $fuso = new DateTimeZone(FUSO_PAINEL);
        $inicio = new DateTimeImmutable(substr($iniciada, 0, 10), $fuso);
        $hoje = new DateTimeImmutable(agora_local()->format('Y-m-d'), $fuso);
        $dia = max(1, (int) $inicio->diff($hoje)->format('%r%a') + 1);
    }
    $programada = null;
    try {
        $programada = db()->query(
            "SELECT id, fase, executar_em, criado_por FROM trocas_fase WHERE status = 'pendente' ORDER BY executar_em ASC LIMIT 1"
        )->fetch() ?: null;
    } catch (Throwable $e) {
        $programada = null; // migração 003 ainda não aplicada
    }
    return [
        'fase' => $fase,
        'fase_pedida' => ler_chave('fase_atual') ?? $fase,
        'iniciada_em' => $iniciada,
        'dia' => $dia,
        'programada' => $programada,
    ];
}

function registrar_evento_painel(string $tipo, string $alvo, string $valor, string $origem): void
{
    db()->prepare('INSERT INTO comandos_sistema (dispositivo_timestamp, tipo, alvo, valor, origem) VALUES (?, ?, ?, ?, ?)')
        ->execute([agora_local()->format('Y-m-d H:i:s'), $tipo, $alvo, $valor, substr($origem, 0, 40)]);
}

// Enfileira a troca de fase para o ESP32, reinicia a contagem de dias e registra em Eventos.
function aplicar_troca_fase(string $fase, string $usuario, string $como): void
{
    db()->prepare("INSERT INTO comandos_pendentes (tipo, alvo, valor, usuario) VALUES ('modo_cultivo', 'modo_cultivo', ?, ?)")
        ->execute([$fase, $usuario]);
    registrar_inicio_fase($fase);
    registrar_evento_painel('fase', $fase, $como, $usuario);
}

// Reenvia ao ESP32 um valor salvo no painel (fase ou horário de luz) que ele perdeu, sem
// duplicar se um envio igual estiver pendente ou tiver sido entregue há menos de 2 min
// (o ESP32 pode informar o valor antigo antes de aplicar o que acabou de receber).
function enfileirar_sincronizacao(string $tipo, string $alvo, string $valor): void
{
    $stmt = db()->prepare(
        "SELECT COUNT(*) FROM comandos_pendentes WHERE tipo = ? AND alvo = ? AND valor = ?
         AND (status = 'pendente' OR entregue_em >= NOW() - INTERVAL 2 MINUTE)"
    );
    $stmt->execute([$tipo, $alvo, $valor]);
    if ((int) $stmt->fetchColumn() > 0) {
        return;
    }
    db()->prepare("INSERT INTO comandos_pendentes (tipo, alvo, valor, usuario) VALUES (?, ?, ?, 'sincronizacao')")
        ->execute([$tipo, $alvo, $valor]);
}

// ---------------- Clima por VPD: limites e formato (iguais aos do firmware) ----------------
// O firmware (interpretarValorClima()) recusa em silêncio o que estiver fora destes limites,
// então o painel e o servidor conferem antes de salvar ou enviar.
const VPD_FAIXA_MIN = 0.2;       // kPa: menor mínimo aceito
const VPD_FAIXA_MAX = 2.5;       // kPa: maior máximo aceito
const VPD_FAIXA_LARGURA = 0.1;   // kPa: diferença mínima entre máximo e mínimo
// Clima com que o ESP32 sai de fábrica (ou volta, se perder a memória): ver "ClimaVpd clima" no firmware.
const CLIMA_PADRAO_FIRMWARE = '0;2;1.20;1.60;28.0;60;3;3';

// null se a faixa serve para o ESP32; senão, o motivo (texto para o usuário).
function erro_faixa_vpd(float $min, float $max): ?string
{
    $br = static fn (float $n): string => str_replace('.', ',', (string) $n);
    if ($min < VPD_FAIXA_MIN - 1e-9) {
        return 'o mínimo não pode ser menor que ' . $br(VPD_FAIXA_MIN) . ' kPa';
    }
    if ($max > VPD_FAIXA_MAX + 1e-9) {
        return 'o máximo não pode passar de ' . $br(VPD_FAIXA_MAX) . ' kPa';
    }
    if ($max - $min < VPD_FAIXA_LARGURA - 1e-9) {
        return 'o máximo precisa ficar pelo menos ' . $br(VPD_FAIXA_LARGURA) . ' kPa acima do mínimo';
    }
    return null;
}

// Comando "clima_vpd": "ativa;fase;min;max;travaTemp;travaUmid;minLigado;minDesligado",
// ex.: "1;2;1.20;1.60;28.0;60;3;3" (fase 0 muda, 1 vegetação, 2 floração, 3 germinação [firmware 2.15];
// tempos mínimos em minutos).
const FASES_CLIMA_CHAVE = [0 => 'muda', 1 => 'vegetativo', 2 => 'floracao', 3 => 'germinacao'];
const FASES_CLIMA_NOME = [0 => 'muda', 1 => 'vegetação', 2 => 'floração', 3 => 'germinação'];

// Trava do umidificador da fase (cada fase tem a sua; a antiga trava única é o valor de reserva).
function trava_umid_da_fase(array $cfg, string $chaveFase, $reserva = 60): int
{
    return (int) round((float) ($cfg['clima_trava_umid_' . $chaveFase] ?? $cfg['clima_trava_umid'] ?? $reserva));
}

function clima_valido(string $valor): bool
{
    if (!preg_match('/^([01]);([0-3]);(\d\.\d{1,2});(\d\.\d{1,2});(\d{2}(?:\.\d)?);(\d{2});(\d{1,2});(\d{1,2})$/', $valor, $m)) {
        return false;
    }
    $travaTemp = (float) $m[5];
    $travaUmid = (int) $m[6];
    $minLigado = (int) $m[7];
    $minDesligado = (int) $m[8];
    return erro_faixa_vpd((float) $m[3], (float) $m[4]) === null
        && $travaTemp >= 15 && $travaTemp <= 40 && $travaUmid >= 30 && $travaUmid <= 95
        && $minLigado >= 1 && $minLigado <= 15 && $minDesligado >= 1 && $minDesligado <= 15;
}

// ---------------- Enchimento automático da caixa d'água (firmware 2.14.0) ----------------
// Comando "caixa_auto": "ativa;min;max" em % da capacidade (70 L), ex.: "1;30;90".
// Limites iguais aos do firmware (interpretarCaixaAuto()): mínimo 5-85 %, máximo 20-95 %
// (acima de 95 % a água entra na zona cega do sensor) e máximo pelo menos 10 pontos acima do mínimo.
const CAIXA_AUTO_MIN_LIMITES = [5, 85];
const CAIXA_AUTO_MAX_LIMITES = [20, 95];
const CAIXA_AUTO_FAIXA_MINIMA = 10;
const CAIXA_AUTO_PADRAO_FIRMWARE = '1;30;90';

function caixa_auto_valido(string $valor): bool
{
    if (!preg_match('/^([01]);(\d{1,2});(\d{1,2})$/', $valor, $m)) {
        return false;
    }
    $min = (int) $m[2];
    $max = (int) $m[3];
    return $min >= CAIXA_AUTO_MIN_LIMITES[0] && $min <= CAIXA_AUTO_MIN_LIMITES[1]
        && $max >= CAIXA_AUTO_MAX_LIMITES[0] && $max <= CAIXA_AUTO_MAX_LIMITES[1]
        && $max - $min >= CAIXA_AUTO_FAIXA_MINIMA;
}

// Como o clima: se o ESP32 reiniciou com o padrão de fábrica (memória apagada) e antes usava
// outro mínimo/máximo, reenvia o último que ele confirmou.
function ressincronizar_caixa_auto_apos_boot(string $valorBoot, int $idEvento): bool
{
    if ($valorBoot !== CAIXA_AUTO_PADRAO_FIRMWARE) {
        return false;
    }
    $stmt = db()->prepare("SELECT valor FROM comandos_sistema WHERE tipo = 'caixa_auto' AND id < ? ORDER BY id DESC LIMIT 1");
    $stmt->execute([$idEvento]);
    $anterior = $stmt->fetchColumn();
    if ($anterior === false || $anterior === $valorBoot || !caixa_auto_valido((string) $anterior)) {
        return false;
    }
    $pendente = (int) db()->query("SELECT COUNT(*) FROM comandos_pendentes WHERE tipo = 'caixa_auto' AND status = 'pendente'")->fetchColumn();
    if ($pendente > 0) {
        return false;
    }
    enfileirar_sincronizacao('caixa_auto', 'caixa', (string) $anterior);
    registrar_evento_painel('dispositivo', 'caixa', 'caixa_auto_reenviado', 'servidor');
    return true;
}

// Depois de reiniciar, o ESP32 informa o clima que tirou da memória (evento "clima_vpd" de origem
// "boot"). Se ele voltou no padrão de fábrica (memória apagada, ex.: regravação com limpeza da flash)
// e antes disso usava outra configuração, reenvia a última que ele tinha confirmado.
// $idEvento = id do evento de boot recém-gravado. Devolve true se enfileirou o reenvio.
function ressincronizar_clima_apos_boot(string $valorBoot, int $idEvento): bool
{
    if ($valorBoot !== CLIMA_PADRAO_FIRMWARE) {
        return false; // a memória do ESP32 está preservada: vale o que ele informou
    }
    $stmt = db()->prepare("SELECT valor FROM comandos_sistema WHERE tipo = 'clima_vpd' AND id < ? ORDER BY id DESC LIMIT 1");
    $stmt->execute([$idEvento]);
    $anterior = $stmt->fetchColumn();
    if ($anterior === false || $anterior === $valorBoot || !clima_valido((string) $anterior)) {
        return false;
    }
    $pendente = (int) db()->query("SELECT COUNT(*) FROM comandos_pendentes WHERE tipo = 'clima_vpd' AND status = 'pendente'")->fetchColumn();
    if ($pendente > 0) {
        return false; // já há um ajuste a caminho (mais novo que o confirmado)
    }
    enfileirar_sincronizacao('clima_vpd', 'clima', (string) $anterior);
    registrar_evento_painel('dispositivo', 'clima', 'clima_reenviado', 'servidor');
    return true;
}

// Mantém a faixa de VPD (e a trava de umidade) do ESP32 igual à da fase em uso, sem ninguém precisar mexer em Comandos.
// O ESP32 guarda uma faixa só (a do comando "clima_vpd"), usada pelo clima do umidificador e pelo
// aquecedor noturno. Esta função reenvia esse comando quando:
//   - a fase do cultivo muda ($modo = 'vegetativo' ou 'floracao'): passa para a faixa da nova fase;
//   - as faixas ou travas são alteradas em Configurações ($modo = null): mesma fase, valores novos.
// Ligado/desligado do clima não muda. Sem registro do ESP32 (firmware antigo), não faz nada.
// Devolve true se enfileirou um comando. Se a faixa ou as travas salvas estiverem fora do que o
// ESP32 aceita, não envia e explica o motivo em $motivo (antes isso passava em silêncio).
function sincronizar_faixa_vpd(?string $modo = null, string $usuario = 'sincronizacao', ?string &$motivo = null): bool
{
    $motivo = null;
    // Ponto de partida: o último pedido ainda não entregue; se não houver, o que o ESP32 confirmou.
    $atual = db()->query("SELECT valor FROM comandos_pendentes WHERE tipo = 'clima_vpd' AND status = 'pendente' ORDER BY id DESC LIMIT 1")->fetchColumn();
    if ($atual === false) {
        $atual = db()->query("SELECT valor FROM comandos_sistema WHERE tipo = 'clima_vpd' ORDER BY id DESC LIMIT 1")->fetchColumn();
    }
    $p = $atual === false ? [] : explode(';', (string) $atual);
    if (count($p) !== 8) {
        return false;
    }
    $chaves = FASES_CLIMA_CHAVE;
    $fase = $modo === null ? (int) $p[1] : ($modo === 'floracao' ? 2 : 1);
    if (!isset($chaves[$fase])) {
        return false;
    }
    $cfg = ler_configuracoes();
    $min = (float) ($cfg['vpd_' . $chaves[$fase] . '_min'] ?? 0);
    $max = (float) ($cfg['vpd_' . $chaves[$fase] . '_max'] ?? 0);
    $travaTemp = (float) ($cfg['clima_trava_temp'] ?? $p[4]);
    $travaUmid = trava_umid_da_fase($cfg, $chaves[$fase], $p[5]);
    $minLigado = (int) ($cfg['clima_min_ligado'] ?? $p[6]);
    $minDesligado = (int) ($cfg['clima_min_desligado'] ?? $p[7]);
    // Mesmos limites que o enviar_comando.php aceita do painel (e que o firmware confere).
    $nomes = FASES_CLIMA_NOME;
    $erroFaixa = erro_faixa_vpd($min, $max);
    if ($erroFaixa !== null) {
        $motivo = 'Faixa de VPD da ' . $nomes[$fase] . ' não enviada ao ESP32: ' . $erroFaixa . '.';
    } elseif ($travaTemp < 15 || $travaTemp > 40 || $travaUmid < 30 || $travaUmid > 95) {
        $motivo = 'Travas do clima não enviadas ao ESP32: use 15 a 40 °C e 30 a 95 %.';
    } elseif ($minLigado < 1 || $minLigado > 15 || $minDesligado < 1 || $minDesligado > 15) {
        $motivo = 'Tempos mínimos do clima não enviados ao ESP32: use de 1 a 15 min.';
    }
    if ($motivo !== null) {
        error_log('sincronizar_faixa_vpd: ' . $motivo);
        // Fica visível em Eventos, no máximo uma vez por dia.
        try {
            $recente = (int) db()->query("SELECT COUNT(*) FROM comandos_sistema WHERE tipo = 'alerta' AND alvo = 'Clima' AND criado_em >= NOW() - INTERVAL 1 DAY")->fetchColumn();
            if ($recente === 0) {
                registrar_evento_painel('alerta', 'Clima', 'faixa_vpd_recusada', 'servidor');
            }
        } catch (Throwable $e) {
            error_log('sincronizar_faixa_vpd (evento): ' . $e->getMessage());
        }
        return false;
    }
    $igual = (int) $p[1] === $fase && abs((float) $p[2] - $min) < 0.005 && abs((float) $p[3] - $max) < 0.005
        && abs((float) $p[4] - $travaTemp) < 0.05 && (int) $p[5] === $travaUmid && (int) $p[6] === $minLigado && (int) $p[7] === $minDesligado;
    if ($igual) {
        return false;
    }
    $valor = ($p[0] === '1' ? '1' : '0') . ';' . $fase . ';' . number_format($min, 2, '.', '') . ';' . number_format($max, 2, '.', '') . ';'
        . number_format($travaTemp, 1, '.', '') . ';' . $travaUmid . ';' . $minLigado . ';' . $minDesligado;
    db()->prepare("DELETE FROM comandos_pendentes WHERE tipo = 'clima_vpd' AND status = 'pendente'")->execute();
    db()->prepare("INSERT INTO comandos_pendentes (tipo, alvo, valor, usuario) VALUES ('clima_vpd', 'clima', ?, ?)")
        ->execute([$valor, substr($usuario, 0, 40)]);
    return true;
}

// Chamado pelo cron.php: executa as trocas programadas cujo horário já chegou.
function executar_trocas_programadas(): int
{
    $agora = agora_local()->format('Y-m-d H:i:s');
    $stmt = db()->prepare("SELECT id, fase, criado_por FROM trocas_fase WHERE status = 'pendente' AND executar_em <= ? ORDER BY executar_em");
    $stmt->execute([$agora]);
    $n = 0;
    foreach ($stmt->fetchAll() as $t) {
        aplicar_troca_fase($t['fase'], (string) ($t['criado_por'] ?? 'programada'), 'programada_executada');
        db()->prepare("UPDATE trocas_fase SET status = 'executada', concluida_em = ? WHERE id = ?")->execute([$agora, $t['id']]);
        $n++;
    }
    return $n;
}

// Timer de cada fase: salvo no painel x último informado pelo ESP32.
function estado_fotoperiodo(?array $config = null): array
{
    $config = $config ?? ler_configuracoes();
    // As duas datas comparadas (atualizado_em e criado_em) vêm do mesmo relógio, o do banco.
    //   confirmado: ESP32 informou o mesmo horário salvo
    //   divergente: ESP32 informou outro horário depois do salvamento
    //   aguardando: horário salvo ainda não confirmado
    $fotoperiodo = [];
    $stmtSalvo = db()->prepare('SELECT atualizado_em, TIMESTAMPDIFF(SECOND, atualizado_em, NOW()) AS idade FROM configuracoes WHERE chave = ?');
    $stmt = db()->prepare(
        "SELECT valor, COALESCE(dispositivo_timestamp, criado_em) AS quando, criado_em
         FROM comandos_sistema
         WHERE tipo = 'fotoperiodo' AND alvo = ?
         ORDER BY id DESC
         LIMIT 1"
    );
    foreach (['vegetativo' => 18, 'floracao' => 12] as $modo => $horasLuz) {
        $salvo = $config['fotoperiodo_' . $modo . '_inicio'];
        $stmtSalvo->execute(['fotoperiodo_' . $modo . '_inicio']);
        $linhaSalvo = $stmtSalvo->fetch() ?: null;
        $stmt->execute([$modo]);
        $ultimo = $stmt->fetch() ?: null;

        if (!$ultimo) {
            $estado = $linhaSalvo ? 'aguardando' : 'sem_confirmacao';
        } elseif ($ultimo['valor'] === $salvo) {
            $estado = 'confirmado';
        } elseif ($linhaSalvo && $ultimo['criado_em'] > $linhaSalvo['atualizado_em']) {
            $estado = 'divergente';
        } elseif (!$linhaSalvo) {
            $estado = 'divergente'; // nada salvo no painel: vale o padrão, e o ESP32 usa outro
        } else {
            $estado = 'aguardando';
        }
        $fotoperiodo[$modo] = [
            'inicio' => $salvo,
            'horas_luz' => $horasLuz,
            'estado' => $estado,
            'confirmado' => $ultimo ? $ultimo['valor'] : null,
            'confirmado_em' => $ultimo ? $ultimo['quando'] : null,
            'salvo_ha_seg' => $linhaSalvo ? (int) $linhaSalvo['idade'] : null,
        ];
    }

    return $fotoperiodo;
}

// ---------------- Duração do modo manual da luz (Etapa 8) ----------------
const LUZ_MANUAL_OPCOES = ['15', '30', '60', '120'];

// Enfileira a duração para o ESP32 (substitui um envio ainda pendente).
function enfileirar_duracao_luz(string $minutos, string $usuario): void
{
    db()->prepare("DELETE FROM comandos_pendentes WHERE tipo = 'luz_duracao' AND status = 'pendente'")->execute();
    db()->prepare("INSERT INTO comandos_pendentes (tipo, alvo, valor, usuario) VALUES ('luz_duracao', 'Luz', ?, ?)")
        ->execute([$minutos, substr($usuario, 0, 30)]);
}

// Duração informada pelo ESP32 (null = firmware antigo, sem esse recurso).
function duracao_luz_esp(): ?array
{
    $e = db()->query("SELECT valor, COALESCE(dispositivo_timestamp, criado_em) AS quando FROM comandos_sistema WHERE tipo = 'luz_duracao' ORDER BY id DESC LIMIT 1")->fetch();
    return $e ? ['minutos' => (string) $e['valor'], 'quando' => $e['quando']] : null;
}

// ---------------- Token do hardware e vinculação (Etapa 7) ----------------
const TOKEN_HW_PREFIXO = 'sd_hw_';
const VINCULO_DISPOSITIVO_MIN = 30;
const ALFABETO_TOKEN = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789'; // sem 0/O e 1/I

function codigo_aleatorio(int $tamanho): string
{
    $s = '';
    for ($i = 0; $i < $tamanho; $i++) {
        $s .= ALFABETO_TOKEN[random_int(0, strlen(ALFABETO_TOKEN) - 1)];
    }
    return $s;
}

function normalizar_codigo_vinculo(string $c): string
{
    return preg_replace('/[^A-Z0-9]/', '', strtoupper(trim($c))) ?? '';
}

function dispositivo_token_info(): array
{
    try {
        $d = db()->query('SELECT token_estado, token_final, token_criado_em, token_ultimo_uso, vinculo_hash, vinculo_expira FROM dispositivos WHERE id = 1')->fetch();
    } catch (Throwable $e) {
        return ['estado' => 'legado', 'final' => null, 'criado_em' => null, 'ultimo_uso' => null, 'vinculo_expira' => null];
    }
    $vinculoValido = $d && $d['vinculo_hash'] && $d['vinculo_expira'] > agora_local()->format('Y-m-d H:i:s');
    return [
        'estado' => $d['token_estado'] ?? 'legado',
        'final' => $d['token_final'] ?? null,
        'criado_em' => $d['token_criado_em'] ?? null,
        'ultimo_uso' => $d['token_ultimo_uso'] ?? null,
        'vinculo_expira' => $vinculoValido ? $d['vinculo_expira'] : null,
    ];
}

// Gera o token definitivo: só o hash fica no banco; o texto volta uma única vez.
function gerar_token_hardware(string $origem, string $evento = 'token_gerado'): string
{
    $token = TOKEN_HW_PREFIXO . codigo_aleatorio(32);
    db()->prepare(
        "UPDATE dispositivos SET token_estado = 'ativo', token_hash = ?, token_final = ?, token_criado_em = ?,
            token_ultimo_uso = NULL, vinculo_hash = NULL, vinculo_expira = NULL WHERE id = 1"
    )->execute([hash('sha256', $token), substr($token, -4), agora_local()->format('Y-m-d H:i:s')]);
    registrar_evento_painel('dispositivo', 'token', $evento . ':' . substr($token, -4), $origem);
    return $token;
}

// Requisições do ESP32 (X-API-Key): token do hardware ou, no modo legado, a API_KEY.
function exigir_dispositivo(): void
{
    $chave = (string) ($_SERVER['HTTP_X_API_KEY'] ?? '');
    $ok = false;
    try {
        garantir_schema_v2();
        $d = db()->query('SELECT token_estado, token_hash, token_ultimo_uso FROM dispositivos WHERE id = 1')->fetch();
        $estado = $d['token_estado'] ?? 'legado';
        if (str_starts_with($chave, TOKEN_HW_PREFIXO)) {
            $ok = $estado === 'ativo' && $d['token_hash'] && hash_equals($d['token_hash'], hash('sha256', $chave));
            $agora = agora_local();
            if ($ok && (!$d['token_ultimo_uso'] || $d['token_ultimo_uso'] < $agora->modify('-1 minute')->format('Y-m-d H:i:s'))) {
                db()->prepare('UPDATE dispositivos SET token_ultimo_uso = ? WHERE id = 1')->execute([$agora->format('Y-m-d H:i:s')]);
            }
        } else {
            $ok = $estado === 'legado' && hash_equals(API_KEY, $chave);
        }
    } catch (Throwable $e) {
        $ok = hash_equals(API_KEY, $chave); // banco sem a migração 006
    }
    if (!$ok) {
        if (ob_get_length()) {
            ob_clean();
        }
        http_response_code(401);
        header('Content-Type: application/json; charset=utf-8');
        echo json_encode(['ok' => false, 'erro' => 'unauthorized']);
        exit;
    }
}

// Queda da câmera registrada por camera_enviar.php: "segundos;causa;codigo;sinal;reiniciou".
function texto_queda_camera(string $extra): array
{
    [$seg, $causa, $codigo, $sinal, $reiniciou] = array_pad(explode(';', $extra), 5, '');
    $textos = [
        'wifi' => 'Perdeu o Wi-Fi',
        'rede' => 'Wi-Fi conectado, mas o site não respondeu (erro ' . $codigo . ')',
        'http' => 'O site recusou as fotos (HTTP ' . $codigo . ')',
        'captura' => 'O sensor da câmera parou de entregar imagens',
        'energia' => 'A placa foi religada (energia, cabo, botão ou gravação)',
        'tensao' => 'A tensão da placa caiu: confira a fonte e o cabo',
        'travou' => 'O programa travou e o watchdog reiniciou a placa',
        'erro' => 'Erro interno do programa reiniciou a placa',
    ];
    $detalhe = $textos[$causa] ?? 'Motivo não informado pela câmera';
    if ((int) $sinal < 0) {
        $detalhe .= ' · sinal ' . (int) $sinal . ' dBm';
    }
    if ($reiniciou === '1' && in_array($causa, ['wifi', 'rede', 'http', 'captura'], true)) {
        $detalhe .= ' · voltou após reiniciar';
    }
    return ['Câmera ficou ' . texto_duracao((int) $seg) . ' sem transmitir', $detalhe];
}

// Atividade recente do dispositivo (Dispositivo → Atividade recente).
function atividade_dispositivo(int $limite = 4): array
{
    $stmt = db()->prepare(
        "SELECT tipo, alvo, valor, COALESCE(dispositivo_timestamp, criado_em) AS quando FROM comandos_sistema
         WHERE tipo = 'dispositivo' OR tipo = 'fotoperiodo' OR (tipo = 'alerta' AND alvo = 'Solo')
         ORDER BY id DESC LIMIT " . max(1, min(20, $limite))
    );
    $stmt->execute();
    $horasLuz = ['vegetativo' => 18, 'floracao' => 12];
    $saida = [];
    foreach ($stmt->fetchAll() as $e) {
        [$valor, $extra] = array_pad(explode(':', (string) $e['valor'], 2), 2, '');
        $item = ['quando' => $e['quando'], 'cor' => 'ok', 'titulo' => $e['valor'], 'detalhe' => ''];
        if ($e['tipo'] === 'fotoperiodo') {
            $inicio = (string) $e['valor'];
            $h = $horasLuz[$e['alvo']] ?? 18;
            $fim = preg_match('/^(\d{2}):(\d{2})$/', $inicio, $m) ? sprintf('%02d:%s', ((int) $m[1] + $h) % 24, $m[2]) : '--:--';
            $item['titulo'] = 'Timer confirmado';
            $item['detalhe'] = ($e['alvo'] === 'floracao' ? 'Floração' : 'Vegetação') . ' · ' . $inicio . ' → ' . $fim;
        } elseif ($e['tipo'] === 'alerta') {
            $semLeitura = $e['valor'] === 'sem_leitura';
            $item['cor'] = $semLeitura ? 'atencao' : 'ok';
            $item['titulo'] = $semLeitura ? 'Sensor de solo sem leitura' : 'Sensor de solo voltou a ler';
            $item['detalhe'] = $semLeitura ? '0% em 3 leituras seguidas' : 'Leituras normais de novo';
        } elseif ($valor === 'camera_voltou') {
            $item['cor'] = 'atencao';
            [$item['titulo'], $item['detalhe']] = texto_queda_camera($extra);
        } elseif ($valor === 'recuperacao') {
            // Vigia do firmware 2.8.2: Wi-Fi conectado, mas sem resposta do servidor.
            [$acao, $seg] = array_pad(explode(':', $extra, 2), 2, '0');
            $tempo = texto_duracao((int) $seg);
            $item['cor'] = 'atencao';
            if ($acao === 'wifi') {
                $item['titulo'] = 'Wi-Fi reconectado pelo ESP32';
                $item['detalhe'] = 'Ficou ' . $tempo . ' sem resposta do servidor';
            } elseif ($acao === 'travada') {
                $item['titulo'] = 'ESP32 reiniciou sozinho';
                $item['detalhe'] = 'A comunicação travou por ' . $tempo;
            } elseif ($acao === 'loop') {
                $item['titulo'] = 'ESP32 reiniciou sozinho';
                $item['detalhe'] = 'O controle travou e o watchdog reiniciou';
            } else {
                $item['titulo'] = 'ESP32 reiniciou sozinho';
                $item['detalhe'] = 'Ficou ' . $tempo . ' sem resposta do servidor';
            }
        } else {
            $mapa = [
                'offline' => ['falha', 'Sem dados', 'O ESP32 parou de enviar leituras'],
                'reconectado' => ['atencao', 'Reconectado', 'Ficou ' . texto_duracao((int) $extra) . ' sem enviar e voltou sozinho'],
                'reiniciou' => ['atencao', 'ESP32 reiniciou', 'Voltou a enviar leituras após reiniciar'],
                'firmware' => ['ok', 'Firmware atualizado', str_replace('>', ' → ', $extra)],
                'token_gerado' => ['atencao', 'Novo token gerado', 'sd_hw_••••' . $extra],
                'token_revogado' => ['falha', 'Token revogado', 'O ESP32 não consegue mais enviar dados'],
                'vinculado' => ['ok', 'Dispositivo vinculado', 'Token sd_hw_••••' . $extra . ' entregue ao ESP32'],
                'vinculo_gerado' => ['ok', 'Token de vinculação gerado', 'Válido por ' . VINCULO_DISPOSITIVO_MIN . ' min'],
                'clima_reenviado' => ['atencao', 'Clima por VPD reenviado', 'O ESP32 voltou no padrão de fábrica e recebeu a configuração anterior'],
                // Atualização remota (firmware 2.16.0)
                'ota_enviada' => ['ok', 'Firmware enviado ao servidor', 'Versão ' . $extra . ' pronta para instalar'],
                'ota_pedida' => ['ok', 'Atualização pedida', 'Versão ' . $extra . ' · aguardando o ESP32'],
                'ota_cancelada' => ['atencao', 'Atualização cancelada', 'O pedido não chegou a ser entregue ao ESP32'],
                'ota_iniciada' => ['ok', 'Atualizando o firmware', 'Baixando a versão ' . $extra],
                'ota_falhou' => ['falha', 'Atualização falhou', texto_falha_ota($extra) . ' · segue na versão anterior'],
                'ota_instalada' => ['ok', 'Firmware atualizado pelo painel', 'Versão ' . $extra . ' rodando'],
                'ota_revertida' => ['falha', 'Atualização desfeita', 'A versão ' . $extra . ' não iniciou direito e o ESP32 voltou à anterior'],
            ];
            if (isset($mapa[$valor])) {
                [$item['cor'], $item['titulo'], $item['detalhe']] = $mapa[$valor];
            }
        }
        $saida[] = $item;
    }
    return $saida;
}

// Motivo de falha informado pelo ESP32 no evento "ota_falhou:<motivo>".
function texto_falha_ota(string $motivo): string
{
    return [
        'conexao' => 'Não conectou ao servidor',
        'http' => 'O servidor recusou o download',
        'sem_resposta' => 'Sem resposta do servidor',
        'tamanho' => 'Tamanho do arquivo inválido',
        'espaco' => 'Sem espaço na partição do ESP32',
        'md5' => 'Arquivo corrompido no download (MD5 diferente)',
        'gravacao' => 'Erro ao gravar na memória do ESP32',
        'download_incompleto' => 'O download parou no meio',
        'mesma_versao' => 'O ESP32 já está nessa versão',
    ][$motivo] ?? ('Motivo: ' . $motivo);
}

function texto_duracao(int $seg): string
{
    if ($seg < 90) {
        return max(1, $seg) . ' s';
    }
    $min = intdiv($seg + 30, 60);
    return $min < 60 ? $min . ' min' : intdiv($min, 60) . 'h' . ($min % 60 ? ' ' . ($min % 60) . 'min' : '');
}

// ---------------- Limpeza do histórico ----------------
// Com leituras a cada 20 s o banco recebe ~4.300 linhas por dia (1,6 milhão por ano). O painel e o
// CSV só usam os últimos 30 dias, então o cron apaga o que passar de RETENCAO_LEITURAS_DIAS.
// Para mudar, defina no config.php:  const RETENCAO_LEITURAS_DIAS = 365;   (0 = nunca apagar)
const RETENCAO_LEITURAS_DIAS_PADRAO = 180;
const RETENCAO_MINIMA_DIAS = 35;       // nunca apaga o que o painel ainda mostra (30 dias)
const RETENCAO_LOTE = 5000;            // linhas por execução do cron (não trava o banco)

function limpar_leituras_antigas(): int
{
    $dias = defined('RETENCAO_LEITURAS_DIAS') ? (int) constant('RETENCAO_LEITURAS_DIAS') : RETENCAO_LEITURAS_DIAS_PADRAO;
    if ($dias <= 0) {
        return 0;
    }
    $dias = max(RETENCAO_MINIMA_DIAS, $dias);
    return (int) db()->exec('DELETE FROM leituras_ambiente WHERE criado_em < NOW() - INTERVAL ' . $dias . ' DAY ORDER BY id ASC LIMIT ' . RETENCAO_LOTE);
}

// Cron: registra "Sem dados" uma vez por queda (a volta é registrada na próxima leitura).
function registrar_offline_dispositivo(): void
{
    $seg = db()->query('SELECT TIMESTAMPDIFF(SECOND, MAX(criado_em), NOW()) FROM leituras_ambiente')->fetchColumn();
    if ($seg === null || $seg === false) {
        return;
    }
    $limite = (int) ler_configuracoes()['dispositivo_sem_dados_min'] * 60;
    if ((int) $seg <= $limite) {
        return;
    }
    $ultimo = db()->query("SELECT valor FROM comandos_sistema WHERE tipo = 'dispositivo' AND alvo = 'conexao' ORDER BY id DESC LIMIT 1")->fetchColumn();
    if ($ultimo !== 'offline') {
        registrar_evento_painel('dispositivo', 'conexao', 'offline', 'servidor');
    }
}

// Status do dispositivo (online/offline, última leitura e dados do ESP32).
// Usado por ao_vivo.php. Os tempos são calculados no servidor.
function dados_status(): array
{
    $config = ler_configuracoes();
    $limiteMin = in_array($config['dispositivo_sem_dados_min'], ['2', '5', '10', '30'], true) ? (int) $config['dispositivo_sem_dados_min'] : 5;

    $ultima = db()->query(
        'SELECT criado_em, dispositivo_timestamp, TIMESTAMPDIFF(SECOND, criado_em, NOW()) AS segundos
         FROM leituras_ambiente ORDER BY id DESC LIMIT 1'
    )->fetch();
    $leituras24h = (int) db()->query('SELECT COUNT(*) FROM leituras_ambiente WHERE criado_em >= NOW() - INTERVAL 24 HOUR')->fetchColumn();

    $disp = null;
    try {
        $disp = db()->query(
            'SELECT nome, modelo, mac, firmware_versao, wifi_rssi, uptime_seg, ultimo_contato,
                    TIMESTAMPDIFF(SECOND, ultimo_contato, NOW()) AS segundos_desde_contato
             FROM dispositivos WHERE id = 1'
        )->fetch() ?: null;
    } catch (Throwable $e) {
        $disp = null; // migração 002 ainda não aplicada
    }

    $segundos = $ultima ? max(0, (int) $ultima['segundos']) : null;
    $avisoOffline = null;
    if ($ultima) {
        $stmt = db()->prepare("SELECT dispositivo_timestamp FROM comandos_sistema WHERE tipo = 'notificacao' AND alvo = 'offline' AND valor = 'enviada' AND criado_em >= ? ORDER BY id DESC LIMIT 1");
        $stmt->execute([$ultima['criado_em']]);
        $avisoOffline = $stmt->fetchColumn() ?: null;
    }
    return [
        'ok' => true,
        'limite_min' => $limiteMin,
        'offline' => $segundos === null || $segundos > $limiteMin * 60,
        'segundos_sem_dados' => $segundos,
        'ultima_leitura' => $ultima ? ($ultima['dispositivo_timestamp'] ?: $ultima['criado_em']) : null,
        'leituras_24h' => $leituras24h,
        'aviso_offline_em' => $avisoOffline,
        'dispositivo' => $disp,
    ];
}
