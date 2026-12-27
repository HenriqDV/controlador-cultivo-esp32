<?php // Estufa da tela Início: cena animada que segue a luz e os relés (estufa.js). A planta desenhada saiu: o fundo vai mostrar a imagem real da câmera. Não precisa de variáveis. ?>
      <section class="estufa" id="estufa" data-estagio="vegetativo" data-luz="off" data-ventilador="off" data-entrada="off" data-saida="off" data-umidificador="off" data-aquecedor="off" aria-label="Estufa do cultivo">
        <div class="estufa-escala" id="estufaEscala">
          <div class="estufa-palco" id="estufaPalco" role="img" aria-label="Estufa do cultivo">
            <svg class="eg-fundo" width="390" height="766" viewBox="0 0 390 766" aria-hidden="true">
        <defs>
          <radialGradient id="gBack" cx="50%" cy="40%" r="75%"><stop offset="0" stop-color="#2c4437"/><stop offset=".6" stop-color="#18271f"/><stop offset="1" stop-color="#0d1511"/></radialGradient>
          <linearGradient id="gCeil" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#080c0a"/><stop offset="1" stop-color="#16231c"/></linearGradient>
          <linearGradient id="gFloor" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#1c2c23"/><stop offset="1" stop-color="#090d0b"/></linearGradient>
          <linearGradient id="gWallL" x1="0" y1="0" x2="1" y2="0"><stop offset="0" stop-color="#090e0b"/><stop offset="1" stop-color="#18261e"/></linearGradient>
          <linearGradient id="gWallR" x1="1" y1="0" x2="0" y2="0"><stop offset="0" stop-color="#090e0b"/><stop offset="1" stop-color="#18261e"/></linearGradient>
          <linearGradient id="gCyl" x1="0" y1="0" x2="1" y2="0"><stop offset="0" stop-color="#171c19"/><stop offset=".35" stop-color="#3b4741"/><stop offset="1" stop-color="#171c19"/></linearGradient>
        </defs>
        <polygon points="0,0 390,0 346,104 44,104" fill="url(#gCeil)"/>
        <rect x="44" y="104" width="302" height="436" fill="url(#gBack)"/>
        <polygon points="0,0 44,104 44,540 0,766" fill="url(#gWallL)"/>
        <polygon points="390,0 346,104 346,540 390,766" fill="url(#gWallR)"/>
        <polygon points="44,540 346,540 390,766 0,766" fill="url(#gFloor)"/>
        <g stroke="rgba(255,255,255,.05)" stroke-width="1" fill="none">
          <path d="M144 104V540M245 104V540M44 322H346"/>
          <path d="M60 130L130 190L96 260L170 330"/>
          <path d="M330 150L270 230L318 300L262 420"/>
          <path d="M110 540L150 470L120 400"/>
          <path d="M0 140L44 190M0 400L44 400M390 140L346 190M390 420L346 420"/>
        </g>
        <g stroke="#2e3a34" stroke-width="3.5" stroke-linecap="round" fill="none">
          <path d="M0 0L44 104M390 0L346 104M0 766L44 540M390 766L346 540"/>
          <path d="M44 104V540M346 104V540M44 104H346M44 540H346"/>
        </g>
        <g fill="#46524b"><circle cx="44" cy="104" r="4"/><circle cx="346" cy="104" r="4"/><circle cx="44" cy="540" r="4"/><circle cx="346" cy="540" r="4"/></g>
        <g stroke="#4a524c" stroke-width="1.5" fill="none"><path d="M125 104V126M265 104V126"/></g>
        <rect x="88" y="126" width="214" height="16" rx="6" fill="#2a332e" stroke="#4a524c"/>
        <rect x="318" y="86" width="16" height="54" fill="#27302b" stroke="#4a524c"/>
        <path d="M318 96H334M318 106H334M318 116H334M318 126H334" stroke="#4a524c" stroke-width="1.2"/>
        <rect x="298" y="138" width="56" height="10" rx="3" fill="#2c3731" stroke="#4a524c"/>
        <rect x="302" y="148" width="48" height="84" rx="6" fill="url(#gCyl)" stroke="#4a524c"/>
        <path d="M302 164H350M302 180H350M302 196H350M302 212H350" stroke="rgba(0,0,0,.35)" stroke-width="1.2"/>
        <rect x="298" y="228" width="56" height="8" rx="3" fill="#2c3731" stroke="#4a524c"/>
        <rect x="4" y="446" width="50" height="50" rx="9" fill="#1c2621" stroke="#4a524c"/>
        <path d="M390 300H356" stroke="#4a524c" stroke-width="9" stroke-linecap="round"/>
      </svg>

            <!-- aquecedor -->
            <div class="eg-aquecedor eg-abs" style="left:62px;top:466px;width:56px;height:130px">
              <svg class="eg-onda" viewBox="0 0 14 30" aria-hidden="true" style="left:8px;top:8px"><path d="M7 30c-5-6 5-10 0-15s5-9 0-15" fill="none" stroke="#ff9a4d" stroke-width="2" stroke-linecap="round"/></svg>
              <svg class="eg-onda" viewBox="0 0 14 30" aria-hidden="true" style="left:22px;top:2px;animation-delay:.8s"><path d="M7 30c-5-6 5-10 0-15s5-9 0-15" fill="none" stroke="#ff9a4d" stroke-width="2" stroke-linecap="round"/></svg>
              <svg class="eg-onda" viewBox="0 0 14 30" aria-hidden="true" style="left:36px;top:10px;animation-delay:1.6s"><path d="M7 30c-5-6 5-10 0-15s5-9 0-15" fill="none" stroke="#ff9a4d" stroke-width="2" stroke-linecap="round"/></svg>
              <svg width="56" height="84" viewBox="0 0 56 84" aria-hidden="true" style="position:absolute;left:0;top:46px;display:block">
                <defs><linearGradient id="gHeat" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#ffd08a"/><stop offset=".55" stop-color="#ff8a3d"/><stop offset="1" stop-color="#c4481e"/></linearGradient></defs>
                <rect x="8" y="78" width="10" height="5" rx="2" fill="#1c2621"/><rect x="38" y="78" width="10" height="5" rx="2" fill="#1c2621"/>
                <rect x="4" y="4" width="48" height="76" rx="11" fill="#262d29" stroke="#4a524c" stroke-width="1.5"/>
                <rect x="11" y="12" width="34" height="46" rx="7" fill="#111513"/>
                <rect class="eg-brilho" x="11" y="12" width="34" height="46" rx="7" fill="url(#gHeat)"/>
                <path d="M11 22H45M11 31H45M11 40H45M11 49H45" stroke="#262d29" stroke-width="3"/>
                <circle cx="20" cy="68" r="4.5" fill="#3b4741" stroke="#5b665f"/>
                <circle class="eg-led-aq" cx="38" cy="68" r="3"/>
              </svg>
            </div>

            <!-- umidificador -->
            <div class="eg-umidificador eg-abs" style="left:282px;top:466px;width:60px;height:130px">
              <i class="eg-nevoa" style="left:20px;top:52px;--dx:-12px"></i>
              <i class="eg-nevoa" style="left:24px;top:52px;--dx:8px;animation-delay:.8s"></i>
              <i class="eg-nevoa" style="left:18px;top:52px;--dx:14px;animation-delay:1.6s"></i>
              <i class="eg-nevoa" style="left:26px;top:52px;--dx:-6px;animation-delay:2.4s"></i>
              <svg width="60" height="78" viewBox="0 0 60 78" aria-hidden="true" style="position:absolute;left:0;top:52px;display:block">
                <rect x="27" y="0" width="6" height="10" rx="2" fill="#3b4741" stroke="#4a524c"/>
                <rect x="14" y="8" width="32" height="12" rx="5" fill="#2c3731" stroke="#4a524c" stroke-width="1.5"/>
                <rect x="8" y="18" width="44" height="56" rx="13" fill="#2a3532" stroke="#4a524c" stroke-width="1.5"/>
                <rect x="18" y="28" width="24" height="30" rx="7" fill="#1d2a30"/>
                <rect x="18" y="38" width="24" height="20" rx="7" fill="#3d7fa6" opacity=".85"/>
                <circle class="eg-led-um" cx="30" cy="66" r="3"/>
              </svg>
            </div>

            <!-- luz: cone, poça e partículas -->
            <div class="eg-abs eg-cone" style="left:-20px;top:142px;width:430px;height:430px;clip-path:polygon(24% 0,76% 0,100% 100%,0 100%);background:linear-gradient(rgba(232,201,119,.42),rgba(232,201,119,.05))"></div>
            <div class="eg-abs eg-cone" style="left:40px;top:560px;width:310px;height:70px;border-radius:50%;background:radial-gradient(rgba(232,201,119,.30),rgba(232,201,119,0) 70%)"></div>
            <div class="eg-abs eg-cone" style="left:0;top:150px;width:390px;height:380px">
              <i class="eg-mote" style="left:150px;top:20px"></i><i class="eg-mote" style="left:220px;top:40px;animation-delay:1.8s"></i><i class="eg-mote" style="left:110px;top:90px;animation-delay:3.4s"></i><i class="eg-mote" style="left:270px;top:110px;animation-delay:5s"></i><i class="eg-mote" style="left:190px;top:10px;animation-delay:2.6s"></i>
            </div>
            <div class="eg-abs eg-leds" style="left:98px;top:131px;width:194px;height:6px"><i class="eg-led"></i><i class="eg-led"></i><i class="eg-led"></i><i class="eg-led"></i><i class="eg-led"></i><i class="eg-led"></i><i class="eg-led"></i><i class="eg-led"></i></div>

            <!-- exaustor de saída (relé 4, junto com a entrada: circulação de ar) -->
            <div class="eg-fluxo eg-fluxo-saida eg-abs" aria-hidden="true" style="left:322px;top:66px;width:8px;height:30px"><i class="eg-chev"></i><i class="eg-chev"></i><i class="eg-chev"></i></div>
            <div class="eg-abs eg-aro" style="left:304px;top:166px;width:44px;height:44px"><div class="eg-giro eg-giro-saida" style="width:36px;height:36px"><svg width="36" height="36" viewBox="0 0 40 40" aria-hidden="true"><g fill="#aebdb3"><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(0 20 20)"/><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(72 20 20)"/><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(144 20 20)"/><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(216 20 20)"/><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(288 20 20)"/></g><circle cx="20" cy="20" r="3.6" fill="#121414" stroke="#4CAF50" stroke-width="1.6"/></svg></div></div>

            <!-- exaustor de entrada (relé 4, junto com a saída: circulação de ar) -->
            <div class="eg-abs eg-aro" style="left:8px;top:450px;width:42px;height:42px"><div class="eg-giro eg-giro-entrada" style="width:34px;height:34px"><svg width="34" height="34" viewBox="0 0 40 40" aria-hidden="true"><g fill="#aebdb3"><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(0 20 20)"/><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(72 20 20)"/><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(144 20 20)"/><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(216 20 20)"/><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(288 20 20)"/></g><circle cx="20" cy="20" r="3.6" fill="#121414" stroke="#4CAF50" stroke-width="1.6"/></svg></div></div>
            <div class="eg-fluxo eg-fluxo-entrada eg-abs" aria-hidden="true" style="left:60px;top:467px;width:44px;height:8px"><i class="eg-chev"></i><i class="eg-chev"></i><i class="eg-chev"></i></div>

            <!-- ventilador oscilante -->
            <div class="eg-fluxo eg-fluxo-vent eg-abs" aria-hidden="true" style="left:262px;top:296px;width:44px;height:8px"><i class="eg-chev"></i><i class="eg-chev"></i><i class="eg-chev"></i></div>
            <div class="eg-abs eg-aro eg-vent" style="left:312px;top:268px;width:64px;height:64px;background:rgba(18,20,20,.9)"><div class="eg-giro eg-giro-vent" style="width:50px;height:50px"><svg width="50" height="50" viewBox="0 0 40 40" aria-hidden="true"><g fill="#aebdb3"><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(0 20 20)"/><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(72 20 20)"/><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(144 20 20)"/><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(216 20 20)"/><ellipse cx="20" cy="9" rx="4.6" ry="9" transform="rotate(288 20 20)"/></g><circle cx="20" cy="20" r="3.6" fill="#121414" stroke="#4CAF50" stroke-width="1.6"/></svg></div></div>

            <!-- noite + degradês para legibilidade -->
            <div class="eg-abs eg-noite" style="inset:0"></div>
            <div class="eg-abs" style="left:0;right:0;top:0;height:96px;background:linear-gradient(rgba(18,20,20,.92),rgba(18,20,20,0));pointer-events:none"></div>
            <div class="eg-abs" style="left:0;right:0;bottom:0;height:190px;background:linear-gradient(rgba(18,20,20,0),rgba(18,20,20,.9));pointer-events:none"></div>

            <!-- título, sininho e selos -->
            <div class="eg-cab">
              <h1 class="titulo-aba sem-sub">In&iacute;cio</h1>
              <button type="button" class="eg-sino" id="btnSino" aria-haspopup="dialog" aria-expanded="false" aria-controls="modalAtencao" aria-label="Pontos de aten&ccedil;&atilde;o">
                <svg data-lucide="bell"></svg><span class="eg-sino-num" id="sinoNum" hidden>0</span>
              </button>
            </div>
            <div class="eg-selos selos-status">
              <span class="selo-status" id="seloConexao"><i></i><span>verificando…</span></span>
              <span class="selo-status neutro" id="seloFase"><svg data-lucide="sprout"></svg><span>--</span></span>
              <span class="selo-status neutro" id="seloLuz"><svg data-lucide="sun"></svg><span><span class="skeleton" id="luzContagem">--</span><span id="luzLegenda"></span></span></span>
            </div>

            <!-- aviso quando o ESP32 não responde -->
            <div class="eg-sem-dados" id="egSemDados" role="status" hidden><svg data-lucide="wifi-off"></svg><span id="egSemDadosTxt">Sem dados do ESP32</span></div>

            <!-- leituras sobrepostas -->
            <div class="eg-leituras">
              <div class="eg-leitura"><div class="eg-leitura-topo"><span>Temp.</span><svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M14 4v10.54a4 4 0 1 1-4 0V4a2 2 0 0 1 4 0Z"/></svg></div><strong id="egTemp">--</strong><small id="egTempFx"></small></div><div class="eg-leitura"><div class="eg-leitura-topo"><span>Umid.</span><svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M12 22a7 7 0 0 0 7-7c0-2-1-3.9-3-5.5s-3.5-4-4-6.5c-.5 2.5-2 4.9-4 6.5C6 11.1 5 13 5 15a7 7 0 0 0 7 7z"/></svg></div><strong id="egUmid">--</strong><small id="egUmidFx"></small></div><div class="eg-leitura"><div class="eg-leitura-topo"><span>VPD</span><svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m12 14 4-4"/><path d="M3.34 19a10 10 0 1 1 17.32 0"/></svg></div><strong id="egVpd">--</strong><small id="egVpdFx"></small></div><div class="eg-leitura"><div class="eg-leitura-topo"><span>Solo</span><svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M7 20h10"/><path d="M10 20c5.5-2.5.8-6.4 3-10"/><path d="M9.5 9.4c1.1.8 1.8 2.2 2.3 3.7-2 .4-3.5.4-4.8-.3-1.2-.6-2.3-1.9-3-4.2 2.8-.5 4.4 0 5.5.8z"/><path d="M14.1 6a7 7 0 0 0-1.1 4c1.9-.1 3.3-.6 4.3-1.4 1-1 1.6-2.3 1.7-4.6-2.7.1-4 1-4.9 2z"/></svg></div><strong id="egSolo">--</strong><small id="egSoloFx"></small></div>
            </div>

            <!-- estágio do cultivo -->
            <div class="eg-chips" aria-label="Estágio do cultivo">
              <div class="eg-chip" data-estagio="germinacao"><svg width="28" height="28" viewBox="0 0 36 36" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M7 30h22"/><path d="M18 30V21"/><path d="M18 22c-4.5 0-6.5-2.5-6.5-5.5 4 0 6.5 2 6.5 5.5zM18 22c3.5 0 5.5-2 5.5-5-3.5 0-5.5 1.8-5.5 5z"/></svg><span>Germinação</span><small id="egDia-germinacao">&nbsp;</small></div><div class="eg-chip" data-estagio="muda"><svg width="28" height="28" viewBox="0 0 36 36" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M7 31h22"/><path d="M18 31V13"/><path d="M18 24c-5 0-7-3-7-6 4.5 0 7 2.5 7 6zM18 20c4.5 0 6.5-2.5 6.5-5.5-4 0-6.5 2.2-6.5 5.5zM18 14c0-3 1.5-5 3.5-6.5"/></svg><span>Muda</span><small id="egDia-muda">&nbsp;</small></div><div class="eg-chip" data-estagio="vegetativo"><svg width="28" height="28" viewBox="0 0 36 36" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M7 32h22"/><path d="M18 32V6"/><path d="M18 27c-5 0-8-3-8-6 5 0 8 2.5 8 6zM18 27c5 0 8-3 8-6-5 0-8 2.5-8 6zM18 19c-4.5 0-7-2.5-7-5.5 4.5 0 7 2 7 5.5zM18 19c4.5 0 7-2.5 7-5.5-4.5 0-7 2-7 5.5z"/></svg><span>Vegetação</span><small id="egDia-vegetativo">&nbsp;</small></div><div class="eg-chip" data-estagio="floracao"><svg width="28" height="28" viewBox="0 0 36 36" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M7 32h22"/><path d="M18 32V14"/><path d="M18 27c-5 0-8-3-8-6 5 0 8 2.5 8 6zM18 27c5 0 8-3 8-6-5 0-8 2.5-8 6z"/><ellipse cx="18" cy="8.5" rx="3.5" ry="6"/></svg><span>Floração</span><small id="egDia-floracao">&nbsp;</small></div>
            </div>
          </div>
        </div>
      </section>
