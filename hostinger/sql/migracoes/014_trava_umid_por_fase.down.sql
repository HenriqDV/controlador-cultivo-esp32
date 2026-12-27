-- Reverte 014 (rodar manualmente): volta à trava única "clima_trava_umid".
DELETE FROM configuracoes WHERE chave IN ('clima_trava_umid_germinacao', 'clima_trava_umid_muda', 'clima_trava_umid_vegetativo', 'clima_trava_umid_floracao');
