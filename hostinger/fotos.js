/* Página "Fotos da câmera": fotos do cartão microSD (cartao.php). A câmera só envia o que for pedido;
   cada foto aberta fica guardada no site e reabre na hora. Carrega depois do app.js. */
(function () {
  const aba = document.getElementById('aba-fotos');
  if (!aba) return;
  const $ = id => document.getElementById(id);
  const selDia = $('ftDia'), horas = $('ftHoras'), aviso = $('ftAviso'), img = $('ftImg'), quadro = $('ftQuadro');
  const LIMITE_MS = 60000;
  const ERROS = {
    firmware_antigo: 'A câmera está com um firmware antigo, que não envia as fotos do cartão. Grave o firmware 1.3.1 ou mais novo.',
    site_desatualizado: 'O arquivo camera_enviar.php do site está desatualizado. Envie de novo a pasta hostinger inteira.',
    sem_cartao: 'A câmera não encontrou o cartão. Confira se ele está encaixado.',
    nao_encontrada: 'Esta foto não está mais no cartão.',
    foto_danificada: 'Esta foto está danificada no cartão.',
    sem_memoria: 'A câmera não teve memória para enviar. Tente de novo.',
    foto_grande: 'Esta foto é grande demais para enviar.',
  };
  let lista = [], atual = null, vez = 0; // vez: descarta respostas de um pedido que já foi trocado

  const pausa = ms => new Promise(r => setTimeout(r, ms));
  const hhmm = h => h.slice(0, 2) + ':' + h.slice(2);
  function rotuloDia(d) {
    const [a, m, dia] = d.split('-').map(Number);
    return new Date(a, m - 1, dia).toLocaleDateString('pt-BR', { weekday: 'short', day: '2-digit', month: '2-digit', year: 'numeric' });
  }
  function avisar(texto, erro) {
    aviso.textContent = texto || '';
    aviso.hidden = !texto;
    aviso.classList.toggle('erro', !!erro);
  }
  // Pergunta até a câmera responder. Devolve null se o usuário já pediu outra coisa.
  async function pedir(pedido, minha, textoEspera, atualizar) {
    const inicio = Date.now();
    avisar(textoEspera);
    for (;;) {
      const r = await fetch('cartao.php?pedido=' + encodeURIComponent(pedido) + (atualizar ? '&atualizar=1' : ''), { cache: 'no-store' });
      atualizar = false;
      const d = await r.json().catch(() => ({ ok: false, erro: 'HTTP ' + r.status }));
      if (minha !== vez) return null;
      if (!d.ok) throw new Error(ERROS[d.erro] || 'Não foi possível carregar (' + d.erro + ').');
      if (!d.aguardando) { avisar(''); return d; }
      if (Date.now() - inicio > LIMITE_MS) throw new Error(d.camera_parada ? 'A câmera não está enviando imagens. Veja se ela está ligada e tente de novo.' : 'A câmera recebeu o pedido, mas não devolveu a resposta em 1 minuto. Veja as linhas "cartão:" no monitor serial.');
      if (d.camera_parada) avisar('A câmera está sem enviar imagens. Aguardando ela voltar…');
      await pausa(800);
      if (minha !== vez) return null;
    }
  }

  async function carregarDias(atualizar) {
    const minha = ++vez;
    try {
      const d = await pedir('dias', minha, 'Lendo o cartão da câmera…', atualizar);
      if (!d) return;
      const dias = d.itens.slice().reverse();
      const antes = selDia.value;
      selDia.innerHTML = dias.map(x => '<option value="' + x + '">' + escapeHtml(rotuloDia(x)) + '</option>').join('');
      selDia.disabled = !dias.length;
      if (!dias.length) {
        lista = []; horas.innerHTML = ''; quadro.hidden = true;
        avisar('Ainda não há fotos no cartão.');
        return;
      }
      if (dias.includes(antes)) selDia.value = antes;
      await carregarDia(atualizar);
    } catch (e) { if (minha === vez) avisar(e.message, true); }
  }
  async function carregarDia(atualizar) {
    const minha = ++vez, dia = selDia.value;
    lista = []; horas.innerHTML = ''; quadro.hidden = true; atual = null;
    try {
      const d = await pedir('dia:' + dia, minha, 'Buscando as fotos do dia…', atualizar);
      if (!d) return;
      lista = d.itens;
      horas.innerHTML = lista.map(h => '<button type="button" class="periodo-botao" data-hora="' + h + '" aria-pressed="false">' + hhmm(h) + '</button>').join('');
      if (lista.length) await abrirFoto(lista[lista.length - 1]);
      else avisar('Nenhuma foto neste dia.');
    } catch (e) { if (minha === vez) avisar(e.message, true); }
  }
  async function abrirFoto(hora) {
    const minha = ++vez, dia = selDia.value, pedido = 'foto:' + dia + ':' + hora;
    atual = hora;
    horas.querySelectorAll('[data-hora]').forEach(b => {
      const on = b.dataset.hora === hora;
      b.classList.toggle('ativo', on);
      b.setAttribute('aria-pressed', String(on));
      if (on) b.scrollIntoView({ block: 'nearest', inline: 'center' });
    });
    const i = lista.indexOf(hora);
    $('ftAnterior').disabled = i <= 0;
    $('ftProxima').disabled = i >= lista.length - 1;
    quadro.hidden = false;
    quadro.classList.add('carregando');
    $('ftBaixar').hidden = true;
    $('ftLegenda').textContent = rotuloDia(dia) + ' às ' + hhmm(hora);
    try {
      const d = await pedir(pedido, minha, 'A câmera está enviando a foto das ' + hhmm(hora) + '…');
      if (!d) return;
      const url = 'cartao.php?pedido=' + encodeURIComponent(pedido) + '&ver=1';
      const nova = new Image();
      nova.src = url;
      await nova.decode();
      if (minha !== vez) return;
      img.src = url;
      img.alt = 'Foto da estufa de ' + $('ftLegenda').textContent;
      img.hidden = false;
      $('ftBaixar').href = url + '&baixar=1';
      $('ftBaixar').hidden = false;
      quadro.classList.remove('carregando');
    } catch (e) { if (minha === vez) { img.hidden = true; avisar(e.message, true); } }
  }

  horas.addEventListener('click', ev => { const b = ev.target.closest('[data-hora]'); if (b) abrirFoto(b.dataset.hora); });
  selDia.addEventListener('change', () => carregarDia());
  $('ftAtualizar').addEventListener('click', () => carregarDias(true));
  function andar(n) { const h = lista[lista.indexOf(atual) + n]; if (atual && h) abrirFoto(h); }
  $('ftAnterior').addEventListener('click', () => andar(-1));
  $('ftProxima').addEventListener('click', () => andar(1));

  let aberta = false;
  window.fotosAbrirAba = function () { if (!aberta) { aberta = true; carregarDias(); } };
  if (typeof abaAtual !== 'undefined' && abaAtual === 'fotos') window.fotosAbrirAba();
})();
