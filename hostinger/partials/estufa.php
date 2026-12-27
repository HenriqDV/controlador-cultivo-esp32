<?php // Estufa da tela Início: vídeo da câmera (camera_ver.php) com as leituras e os aparelhos em um painel compacto. Quem atualiza é o estufa.js. ?>
      <section class="estufa" id="estufa" data-camera="aguardando" aria-label="Estufa do cultivo">
        <div class="estufa-escala" id="estufaEscala">
          <div class="estufa-palco" id="estufaPalco" role="group" aria-label="Estufa do cultivo">
            <img class="eg-video" id="egVideo" alt="Imagem da c&acirc;mera dentro da estufa" hidden>
            <div class="eg-sem-imagem" id="egSemImagem">
              <svg width="34" height="34" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M14.5 4h-5L7 7H4a2 2 0 0 0-2 2v9a2 2 0 0 0 2 2h16a2 2 0 0 0 2-2V9a2 2 0 0 0-2-2h-3l-2.5-3z"/><circle cx="12" cy="13" r="3"/></svg>
              <span id="egSemImagemTxt">Procurando a c&acirc;mera&hellip;</span>
            </div>

            <!-- câmera, fase e sininho (a conexão do ESP32 só aparece quando cai) -->
            <h1 class="eg-titulo">In&iacute;cio</h1>
            <div class="eg-cab">
              <div class="eg-selos selos-status">
                <span class="selo-status neutro" id="seloCamera"><i></i><span>C&acirc;mera</span></span>
                <span class="selo-status neutro" id="seloFase"><svg data-lucide="sprout"></svg><span>--</span></span>
                <span class="selo-status" id="seloConexao"><i></i><span>verificando&hellip;</span></span>
              </div>
              <button type="button" class="eg-sino" id="btnSino" aria-haspopup="dialog" aria-expanded="false" aria-controls="modalAtencao" aria-label="Pontos de aten&ccedil;&atilde;o">
                <svg data-lucide="bell"></svg><span class="eg-sino-num" id="sinoNum" hidden>0</span>
              </button>
            </div>

            <div class="eg-base">
              <button type="button" class="eg-ampliar" id="btnAmpliar" aria-haspopup="dialog" aria-label="Ver a imagem inteira da c&acirc;mera" title="Ver a imagem inteira" hidden><svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M15 3h6v6M9 21H3v-6M21 3l-7 7M3 21l7-7"/></svg></button>
              <div class="eg-leituras">
                <div class="eg-leitura"><span>Temp.</span><strong id="egTemp">--</strong><small id="egTempFx" hidden></small></div>
                <div class="eg-leitura"><span>Umid.</span><strong id="egUmid">--</strong><small id="egUmidFx" hidden></small></div>
                <div class="eg-leitura"><span>VPD</span><strong id="egVpd">--</strong><small id="egVpdFx" hidden></small></div>
                <div class="eg-leitura"><span>Solo</span><strong id="egSolo">--</strong><small id="egSoloFx" hidden></small></div>
              </div>
              <div class="eg-aparelhos" id="egAparelhos">
                <div class="eg-ap" data-ap="luz"><i><svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><circle cx="12" cy="12" r="4"/><path d="M12 2v2M12 20v2M4.9 4.9l1.4 1.4M17.7 17.7l1.4 1.4M2 12h2M20 12h2M4.9 19.1l1.4-1.4M17.7 6.3l1.4-1.4"/></svg></i><span>Luz</span><small>--</small></div>
                <div class="eg-ap" data-ap="ventilador"><i><svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M10.827 16.379a6.082 6.082 0 0 1-8.618-7.002l5.412 1.45a6.082 6.082 0 0 1 7.002-8.618l-1.45 5.412a6.082 6.082 0 0 1 8.618 7.002l-5.412-1.45a6.082 6.082 0 0 1-7.002 8.618l1.45-5.412Z"/><path d="M12 12v.01"/></svg></i><span>Ventilador</span><small>--</small></div>
                <div class="eg-ap" data-ap="exaustao"><i><svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M17.7 7.7a2.5 2.5 0 1 1 1.8 4.3H2"/><path d="M9.6 4.6A2 2 0 1 1 11 8H2"/><path d="M12.6 19.4A2 2 0 1 0 14 16H2"/></svg></i><span>Exaust&atilde;o</span><small>--</small></div>
                <div class="eg-ap" data-ap="umidificador"><i><svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M7 16.3c2.2 0 4-1.83 4-4.05 0-1.16-.57-2.26-1.71-3.19S7.29 6.75 7 5.3c-.29 1.45-1.14 2.84-2.29 3.76S3 11.1 3 12.25c0 2.22 1.8 4.05 4 4.05z"/><path d="M12.56 6.6A10.97 10.97 0 0 0 14 3.02c.5 2.5 2 4.9 4 6.5s3 3.5 3 5.5a6.98 6.98 0 0 1-11.91 4.97"/></svg></i><span>Umidificador</span><small>--</small></div>
                <div class="eg-ap" data-ap="aquecedor"><i><svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M8.5 14.5A2.5 2.5 0 0 0 11 12c0-1.38-.5-2-1-3-1.072-2.143-.224-4.054 2-6 .5 2.5 2 4.9 4 6.5 2 1.6 3 3.5 3 5.5a7 7 0 1 1-14 0c0-1.153.433-2.294 1-3a2.5 2.5 0 0 0 2.5 2.5z"/></svg></i><span>Aquecedor</span><small>--</small></div>
              </div>
            </div>
          </div>
        </div>
      </section>

      <!-- imagem inteira da câmera -->
      <dialog class="eg-cheia" id="egCheia" aria-label="C&acirc;mera da estufa">
        <img id="egCheiaImg" alt="Imagem inteira da c&acirc;mera dentro da estufa">
        <button type="button" class="modal-atencao-fechar" id="btnFecharCheia" aria-label="Fechar"><svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M18 6 6 18M6 6l12 12"/></svg></button>
      </dialog>
