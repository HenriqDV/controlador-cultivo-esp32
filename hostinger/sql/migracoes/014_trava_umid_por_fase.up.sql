-- Firmware 2.15.0: a trava do umidificador passa a ser por fase (a germinação precisa de ar bem úmido).
-- Muda, vegetação e floração começam com a trava única que já estava salva; a germinação usa o padrão (90%).
INSERT IGNORE INTO configuracoes (chave, valor) SELECT 'clima_trava_umid_muda', valor FROM configuracoes WHERE chave = 'clima_trava_umid';
INSERT IGNORE INTO configuracoes (chave, valor) SELECT 'clima_trava_umid_vegetativo', valor FROM configuracoes WHERE chave = 'clima_trava_umid';
INSERT IGNORE INTO configuracoes (chave, valor) SELECT 'clima_trava_umid_floracao', valor FROM configuracoes WHERE chave = 'clima_trava_umid';
