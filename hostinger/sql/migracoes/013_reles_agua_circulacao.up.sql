-- Firmware 2.14.0: o relé 4 passa a ligar os dois exaustores juntos ("Circulacao de Ar") e o
-- relé 7 deixa de ser a Saída de Ar para encher a caixa d'água ("Entrada de Agua").
-- O histórico do relé 4 segue com o nome novo. Os registros antigos da Saída de Ar ficam como
-- estão (era outro aparelho) e não viram registros da entrada de água.
UPDATE comandos_sistema SET alvo = 'Circulacao de Ar' WHERE tipo = 'rele' AND alvo = 'Entrada de Ar';
-- Comandos ainda não entregues com os nomes antigos: o firmware novo não os reconhece.
DELETE FROM comandos_pendentes WHERE status = 'pendente' AND tipo = 'rele' AND alvo IN ('Entrada de Ar', 'Saida de Ar');
