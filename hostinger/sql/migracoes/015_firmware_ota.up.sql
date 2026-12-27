-- Firmware 2.16.0: arquivos .bin enviados pelo painel para a atualização remota (OTA).
-- Os arquivos ficam em firmware_ota/ (pasta protegida por .htaccess, com nome aleatório).
CREATE TABLE IF NOT EXISTS firmware_ota (
  id INT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,
  versao VARCHAR(20) NOT NULL,
  arquivo VARCHAR(80) NOT NULL,
  tamanho INT UNSIGNED NOT NULL,
  md5 CHAR(32) NOT NULL,
  sha256 CHAR(64) NOT NULL,
  enviado_por VARCHAR(40) NULL,
  criado_em TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;
