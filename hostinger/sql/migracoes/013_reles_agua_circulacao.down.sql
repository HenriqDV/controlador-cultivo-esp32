-- Reverte 013 (rodar manualmente). Os registros da Entrada de Agua ficam como estão.
UPDATE comandos_sistema SET alvo = 'Entrada de Ar' WHERE tipo = 'rele' AND alvo = 'Circulacao de Ar';
