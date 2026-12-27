/* Estufa da tela Início (index.php + partials/estufa.php).
   Mostra o vídeo da câmera (camera_ver.php) e, sobre ele, o estado que o app.js já mantém
   (relés, leitura, fase, configurações). A aparência fica no app.css. Carrega depois do app.js. */
(function () {
  const raiz = document.getElementById('estufa');
  if (!raiz) return;
  const escala = document.getElementById('estufaEscala');
  const palco = document.getElementById('estufaPalco');
  const sino = document.getElementById('btnSino');
  const sinoNum = document.getElementById('sinoNum');
  const modal = document.getElementById('modalAtencao');
  const btnFechar = document.getElementById('btnFecharAtencao');

  const ESTAGIOS = { germinacao: 'Germinação', muda: 'Muda', vegetativo: 'Vegetação', floracao: 'Floração' };
  // Faixa de VPD de cada estágio: índice de FASES_CLIMA (0 muda, 1 vegetação, 2 floração).
  const INDICE_VPD = { germinacao: 3, muda: 0, vegetativo: 1, floracao: 2 };  // índice da fase no clima (FASES_CLIMA)

  /* ---------- Escala: o palco tem 390 px de largura e acompanha o espaço disponível ---------- */
  function ajustarEscala() {
    const w = escala.clientWidth;
    if (w > 0) raiz.style.setProperty('--eg-s', (w / 390).toFixed(4));
  }
  ajustarEscala();
  if (window.ResizeObserver) new ResizeObserver(ajustarEscala).observe(escala);
  else window.addEventListener('resize', ajustarEscala);

  /* ---------- Estágio do cultivo ---------- */
  // Fase vinda do calendário de manejo (manejo.js): a que contém o dia de hoje, com o "dia N" dela.
  // Sem fase marcada para hoje, vale o modo de luz do ESP32 (vegetação ou floração).
  function estagioAtual() {
    const floracaoNoEsp = typeof ultimoModoAtual !== 'undefined' && ultimoModoAtual === 'floracao';
    const cal = typeof window.manejoFaseHoje === 'function' ? window.manejoFaseHoje() : null;
    // Floração já ligada no ESP32 vale sempre sobre uma fase anterior: o que de fato controla a luz não pode ser contrariado pela data.
    if (cal && !(floracaoNoEsp && cal.id !== 'floracao')) return { id: cal.id, dia: cal.dia, calculada: true };
    return { id: floracaoNoEsp ? 'floracao' : 'vegetativo', dia: null, calculada: false };
  }
  function diaDoEstagio(est) {
    if (est.dia) return est.dia;
    if (typeof CICLO !== 'undefined' && CICLO && (CICLO.fase_pedida || CICLO.fase) === est.id && CICLO.dia) return CICLO.dia;
    return null;
  }
  // Texto do selo "Fase" quando a fase vem do calendário (senão o app.js usa o texto padrão ao receber null).
  window.estagioRotuloSelo = function () {
    const est = estagioAtual();
    return est.calculada ? ESTAGIOS[est.id] + ' · dia ' + est.dia : null;
  };

  /* ---------- Estado dos aparelhos ---------- */
  function reles() { return (typeof relesEstado === 'object' && relesEstado) || {}; }
  function ligado(nome) { return (reles()[nome] || {}).valor === 'ligado'; }
  function luzLigada() {
    const r = reles().Luz;
    if (r) return r.valor === 'ligado';
    try { return !!estadoEDuracaoLuz(modoAtualParaLuz).ligada; } catch (e) { return false; }
  }
  // Próxima troca da luz pelo timer, só quando o relé está de acordo com ele (senão é comando manual).
  function textoLuz(ligada) {
    try {
      const t = estadoEDuracaoLuz(modoAtualParaLuz);
      if (t.ligada === ligada) return (ligada ? 'apaga ' : 'liga ') + t.proximaHHMM;
    } catch (e) { /* timer ainda não carregado */ }
    return ligada ? 'ligada' : 'desligada';
  }
  function escreverAparelho(nome, on, texto) {
    const el = raiz.querySelector('.eg-ap[data-ap="' + nome + '"]');
    el.classList.toggle('ligado', on);
    el.querySelector('small').textContent = texto;
  }

  /* ---------- Leituras sobrepostas ---------- */
  function num(v) { const n = Number(v); return v === null || v === undefined || v === '' || !isFinite(n) ? null : n; }
  // A faixa ideal só aparece quando o valor está fora dela.
  function escrever(id, valor, texto, faixaTxt, fora) {
    const v = document.getElementById(id), f = document.getElementById(id + 'Fx');
    if (!v || !f) return;
    fora = !!fora && valor !== null;
    v.textContent = valor === null ? '--' : texto;
    f.textContent = 'ideal ' + faixaTxt;
    f.hidden = !fora;
    v.closest('.eg-leitura').classList.toggle('fora', fora);
  }
  function atualizarLeituras(est) {
    const l = (typeof ultimaLeitura !== 'undefined' && ultimaLeitura) || {};
    const c = CONFIG || {};
    const t = num(l.temp_interna), u = num(l.umid_interna), vpd = num(l.vpd), solo = num(l.solo_percentual);
    const tMin = Number(c.temp_alerta_min), tMax = Number(c.temp_alerta_max);
    const uMin = Number(c.umid_alerta_min), uMax = Number(c.umid_alerta_max);
    const sMin = Number(c.solo_ideal_min), sMax = Number(c.solo_ideal_max);
    const fx = (typeof faixaDaFase === 'function') ? faixaDaFase(INDICE_VPD[est.id]) : { min: 0, max: 0 };
    const fora = (v, a, b) => v !== null && isFinite(a) && isFinite(b) && (v < a || v > b);
    escrever('egTemp', t, brN(t, 1) + '°C', tMin + '–' + tMax + '°C', fora(t, tMin, tMax));
    escrever('egUmid', u, Math.round(u) + '%', uMin + '–' + uMax + '%', fora(u, uMin, uMax));
    escrever('egVpd', vpd, brN(vpd, 2), fmtKpa(fx.min) + '–' + fmtKpa(fx.max), fora(vpd, fx.min, fx.max));
    escrever('egSolo', solo, Math.round(solo) + '%', sMin + '–' + sMax + '%', fora(solo, sMin, sMax));
  }

  /* ---------- Atualização das leituras e dos aparelhos ---------- */
  function atualizar() {
    const est = estagioAtual();
    // Sem comunicação com o ESP32 não dá para afirmar o que está ligado.
    const offline = typeof dispositivoOffline === 'function' && dispositivoOffline();
    const luz = !offline && luzLigada();
    escreverAparelho('luz', luz, offline ? '--' : textoLuz(luz));
    // Firmware 2.14.0: os dois exaustores ligam juntos pelo relé 4 ("Circulacao de Ar").
    [['ventilador', 'Ventilador'], ['exaustao', 'Circulacao de Ar'], ['umidificador', 'Umidificador'], ['aquecedor', 'Aquecedor']].forEach(([nome, rele]) => {
      const on = !offline && ligado(rele);
      escreverAparelho(nome, on, offline ? '--' : (on ? 'ligad' : 'desligad') + (nome === 'exaustao' ? 'a' : 'o'));
    });
    const dia = diaDoEstagio(est);
    palco.setAttribute('aria-label', 'Estufa na fase ' + ESTAGIOS[est.id].toLowerCase() + (dia ? ', dia ' + dia : ''));
    atualizarLeituras(est);
  }
  atualizar();
  setInterval(() => { if (!document.hidden && typeof abaAtual !== 'undefined' && abaAtual === 'inicio') { try { atualizar(); } catch (e) { console.warn('estufa:', e); } } }, 2000);
  document.addEventListener('visibilitychange', () => { if (!document.hidden) { ajustarEscala(); try { atualizar(); } catch (e) { /* ignora */ } } });

  /* ---------- Poupar bateria: animações paradas com a aba oculta ou a cena fora da tela ---------- */
  let naTela = true;
  function aplicarPausa() { raiz.dataset.pausado = (document.hidden || !naTela) ? '1' : '0'; }
  if (window.IntersectionObserver) new IntersectionObserver(es => { naTela = es[es.length - 1].isIntersecting; aplicarPausa(); }, { threshold: 0.01 }).observe(raiz);
  document.addEventListener('visibilitychange', aplicarPausa);
  aplicarPausa();

  /* ---------- Vídeo da câmera ---------- */
  // Um pedido por vez: o servidor segura a resposta até chegar um quadro novo (até 5 s).
  const video = document.getElementById('egVideo');
  const cheia = document.getElementById('egCheia');
  const cheiaImg = document.getElementById('egCheiaImg');
  const btnAmpliar = document.getElementById('btnAmpliar');
  const semImagemTxt = document.getElementById('egSemImagemTxt');
  const PARADA_MS = 15000;              // quadro mais velho que isso não é "ao vivo"
  const SEM_INTERACAO_MS = 5 * 60000;   // painel esquecido aberto: a câmera volta a 1 foto a cada 3 s
  let quadroId = '0', quadroEm = 0;     // número do último quadro e quando foi recebido pelo servidor (relógio do navegador)
  let urlAtual = null, falhasVideo = 0, ultimaInteracao = Date.now();
  ['pointerdown', 'keydown', 'wheel', 'touchmove', 'pointermove'].forEach(t =>
    document.addEventListener(t, () => { ultimaInteracao = Date.now(); }, { passive: true }));

  const pausa = ms => new Promise(r => setTimeout(r, ms));
  function videoVisivel() { return !document.hidden && (cheia.open || (naTela && raiz.offsetParent !== null)); }

  async function mostrarQuadro(blob) {
    const url = URL.createObjectURL(blob);
    try {
      const teste = new Image();
      teste.src = url;
      await teste.decode();   // só troca com a imagem pronta: sem piscar
    } catch (e) { URL.revokeObjectURL(url); throw e; }
    video.src = url;
    if (cheia.open) cheiaImg.src = url;
    if (urlAtual) URL.revokeObjectURL(urlAtual);
    urlAtual = url;
    video.hidden = false;
    btnAmpliar.hidden = false;
    document.getElementById('egSemImagem').hidden = true;
  }
  async function buscarQuadro() {
    const vivo = Date.now() - ultimaInteracao < SEM_INTERACAO_MS ? '&vivo=1' : '';
    const abortar = new AbortController();
    const limite = setTimeout(() => abortar.abort(), 15000);
    try {
      const r = await fetch('camera_ver.php?desde=' + quadroId + vivo, { cache: 'no-store', signal: abortar.signal });
      if (!r.ok) throw new Error('HTTP ' + r.status);
      const id = r.headers.get('X-Quadro');
      if (r.status === 200) {
        const blob = await r.blob();
        await mostrarQuadro(blob);
        quadroId = id || '0';
      }
      if (id) quadroEm = Date.now() - Number(r.headers.get('X-Idade-Ms') || 0);
      return r.status === 200;
    } finally { clearTimeout(limite); }
  }
  function atualizarSeloCamera() {
    const idade = quadroEm ? Date.now() - quadroEm : null;
    const estado = !urlAtual ? 'aguardando' : idade < PARADA_MS ? 'ao-vivo' : 'parada';
    raiz.dataset.camera = estado;
    const selo = document.getElementById('seloCamera');
    selo.classList.toggle('off', estado === 'parada');
    selo.querySelector('span').textContent = estado === 'ao-vivo' ? 'Ao vivo'
      : estado === 'parada' ? 'Câmera parada há ' + textoHa(Math.round(idade / 1000)) : 'Sem imagem';
  }
  (async function rodarVideo() {
    for (;;) {
      if (!videoVisivel()) { await pausa(300); continue; }
      let novo = false;
      try {
        novo = await buscarQuadro();
        falhasVideo = 0;
        if (!urlAtual) semImagemTxt.textContent = 'A câmera ainda não enviou nenhuma imagem.';
      } catch (e) {
        falhasVideo++;
        if (!urlAtual) semImagemTxt.textContent = 'Não foi possível carregar a câmera. Tentando de novo…';
      }
      atualizarSeloCamera();
      const parada = !quadroEm || Date.now() - quadroEm > PARADA_MS;
      await pausa(falhasVideo ? Math.min(15000, 1500 * falhasVideo) : novo ? 50 : parada ? 3000 : 100);
    }
  })();
  setInterval(atualizarSeloCamera, 1000);

  btnAmpliar.addEventListener('click', () => { cheiaImg.src = urlAtual; cheia.showModal(); });
  document.getElementById('btnFecharCheia').addEventListener('click', () => cheia.close());

  /* ---------- Sininho e popup de pontos de atenção ---------- */
  window.atualizarEstufa = function () { try { atualizar(); } catch (e) { console.warn('estufa:', e); } };

  window.atualizarSino = function (n) {
    if (typeof n !== 'number') n = document.querySelectorAll('#iniStatusLista .ini-item').length;
    sinoNum.textContent = n > 99 ? '99+' : String(n);
    sinoNum.hidden = n === 0;
    sino.classList.toggle('tem', n > 0);
    sino.setAttribute('aria-label', n === 0 ? 'Pontos de atenção: nenhum' : 'Pontos de atenção: ' + n);
  };
  function abrirAtencao() {
    modal.hidden = false;
    document.body.classList.add('modal-aberto');
    sino.setAttribute('aria-expanded', 'true');
    if (window.lucide) lucide.createIcons();
    btnFechar.focus();
  }
  window.fecharAtencao = function (devolverFoco) {
    if (modal.hidden) return;
    modal.hidden = true;
    document.body.classList.remove('modal-aberto');
    sino.setAttribute('aria-expanded', 'false');
    if (devolverFoco !== false) sino.focus();
  };
  sino.addEventListener('click', abrirAtencao);
  btnFechar.addEventListener('click', () => window.fecharAtencao(true));
  document.getElementById('modalAtencaoFundo').addEventListener('click', () => window.fecharAtencao(true));
  document.addEventListener('keydown', ev => {
    if (modal.hidden) return;
    if (ev.key === 'Escape') { ev.preventDefault(); window.fecharAtencao(true); return; }
    if (ev.key !== 'Tab') return;
    // Mantém o foco dentro do popup.
    const itens = Array.from(modal.querySelectorAll('button:not([tabindex="-1"]), a[href]')).filter(el => el.offsetParent !== null);
    if (!itens.length) return;
    const primeiro = itens[0], ultimo = itens[itens.length - 1];
    if (ev.shiftKey && document.activeElement === primeiro) { ev.preventDefault(); ultimo.focus(); }
    else if (!ev.shiftKey && document.activeElement === ultimo) { ev.preventDefault(); primeiro.focus(); }
  });
  window.atualizarSino(0);
})();
