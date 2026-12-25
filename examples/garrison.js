'use strict';
const el = id => document.getElementById(id);
const text = (id, value) => { el(id).textContent = value; };
const port = new URLSearchParams(location.search).get('port') || '8080';
const caps = ['cmd.v1','view.v1','garrison.v1'];
let ws, token, me, cursor = new ViewCursor(), serial = 0, pending, selected = -1;
const units = {
  bolt: ['连弩','速射','#75e7c9','M4 26L26 4M16 5L27 4L26 15M6 10Q21 10 22 26L6 10Z'],
  frost: ['霜灯','减速','#8bd8ff','M16 2V30M4 9L28 23M4 23L28 9M10 6L16 11L22 6M10 26L16 21L22 26'],
  rail: ['轨炮','穿甲','#ffc978','M5 23L21 4L28 10L12 29ZM10 20L18 26M6 26L3 29'],
  mortar: ['火铳','溅射','#ff9c82','M5 15L16 5L26 19L18 26ZM10 28H29M4 4L7 7M20 23L29 27']
};
function node(tag, value, cls='') {
  const x = document.createElement(tag);
  x.textContent = value;
  x.className = cls;
  return x;
}
function tile(kind, label, sub, action, disabled, cls='') {
  const b = node('button','','tile '+cls);
  if (kind) {
    const [, , color, path] = units[kind];
    // Only static, local icon definitions. Network text uses textContent.
    b.innerHTML = `<svg width="28" height="28" viewBox="0 0 32 32" fill="none" stroke="${color}" stroke-linejoin="round" stroke-width="2.4"><path d="${path}"/></svg>`;
  }
  b.append(node('span',label),node('small',sub));
  b.disabled = disabled;
  b.onclick = action;
  return b;
}
function draw() {
  const view = cursor.active, room = view?.room, pub = view?.public, own = view?.private;
  const blocked = !!pending || cursor.awaiting || !!cursor.draft || cursor.gap;
  const offline = !ws || ws.readyState !== WebSocket.OPEN;
  el('lobby').hidden = !!room;
  el('game').hidden = !room;
  for (const id of ['join','watch','create']) el(id).disabled = blocked;
  el('name').disabled = !!token || blocked;
  el('retry').hidden = !token || !offline || !!pending;
  if (!room) return;
  el('leave').disabled = el('sync').disabled = offline || blocked;
  text('code',room.code);
  const index = room.seats.findIndex(s=>s?.playerId === me);
  text('who',index < 0 ? '只读观战' : '我的防线 · '+(index+1)+' 路');
  text('viewers',room.spectatorCount+' 人观战');
  el('members').replaceChildren(...room.seats.map((s,i)=>{
    const row = node('div','','row');
    row.append(node('span', (i+1)+' 路　'+(s?.name || '等待加入')),
      node('small',s ? (s.connected ? '在线' : '离线') : '空位','end'));
    return row;
  }));
  el('own').hidden = !own;
  el('ready').hidden = !own || pub?.phase !== 'PREP';
  if (!pub) {
    text('note','这是旧版联调房，请离房后创建烽桥守夜房间。');
    return;
  }
  const wave = pub.wave, prep = pub.phase === 'PREP';
  text('wave',pub.round+' / '+pub.rounds);
  text('hp',pub.hp+' / '+pub.maxHp);
  text('enemy',prep ? `每路 ${wave.enemies} 敌 · 生命 ${wave.hp} · 护甲 ${wave.armor}`+
    (wave.bossHp ? ' · 末位首领 '+wave.bossHp : '') : '已结算 '+pub.history.length+' 波');
  text('outcome',({PREP:'整备 '+pub.readyCount+'/'+room.seats.length,WON:'守桥成功',LOST:'桥防失守',ABORTED:'队员离开 · 本局中止'})[pub.phase]);
  el('reports').replaceChildren();
  if (!pub.history.length) el('reports').append(node('div','所有席位到齐并准备后自动结算。','muted'));
  for (const r of [...pub.history].reverse()) {
    const row = node('div','第 '+r.round+' 波　桥防 '+r.before+' → '+r.after);
    r.lanes.forEach((l,i)=>row.append(node('p',`${i+1} 路　击杀 ${l.kills}　联防救下 ${l.saved}　漏伤 ${l.damage}`,'muted')));
    el('reports').append(row);
  }
  if (!own) return;
  const locked = blocked || offline || !prep || own.ready;
  text('gold',own.gold+' 金');
  text('ready',own.ready ? '取消准备' : '准备迎敌');
  el('ready').disabled = blocked || offline || !prep;
  text('freeze',own.frozen ? '取消冻结' : '冻结一波');
  el('freeze').disabled = locked;
  el('reroll').disabled = locked || own.gold < 1;
  el('offers').replaceChildren(...own.offers.map((k,i)=>{
    if (!k) return tile(null,'已购','等待刷新',null,true,'empty');
    const a = own.arsenal[k];
    const b = tile(k,units[k][0]+' · '+a.cost+' 金',units[k][1]+'　攻 '+a.damage+' / '+a.period+' 拍',
        ()=>order('buy',{from:i}),locked || own.gold < a.cost);
    b.title = '射程 '+a.reach+'，点击购买到备战区';
    return b;
  }));
  el('lane').replaceChildren();
  el('bench').replaceChildren();
  const src = own.slots[selected];
  own.slots.forEach((u,i)=>{
    const label = i === 4 ? '联防' : i < 4 ? '阵位 '+(i+1) : '备战 '+(i-4);
    const slot = tile(u?.kind,u ? units[u.kind][0] : '＋',u ? '★'.repeat(u.tier) : label,()=>{
      if (selected === i) selected = -1;
      else if (!src) selected = i;
      else return order('move',{from:selected,to:i});
      draw();
    },locked || (!src && !u),[u?'':'empty',i===4?'relay':'',i===selected?'selected':''].join(' '));
    slot.title = label;
    el(i<5?'lane':'bench').append(slot);
  });
  el('sell').disabled = locked || !src;
  text('sell',src ? '出售 +'+Math.floor(own.arsenal[src.kind].cost*2**(src.tier-1)/2)+' 金' : '出售选中');
  text('hint',!prep ? '本局结束。离房后可重新创建。' : own.ready ? '已锁定布阵，等待其他防线准备。' :
    src ? '点击目标位置移动或交换。同种同星自动合并，最高三星。再次点击原位取消。' :
    '先买补给，再点备战区的武器和目标阵位。金色联防位只拦截全队漏敌。');
}
function send(t,fields={},gp={}) {
  const msg = {t,rid:++serial,...fields,gp};
  if (t !== 'hello' && t !== 'state.resync') gp.commandId = crypto.randomUUID();
  pending = msg;
  ws.send(JSON.stringify(msg));
  draw();
}
function order(op,fields) {
  const view = cursor.active;
  const gp = {roomId:view.roomId,round:view.public.round};
  selected = -1;
  text('note','');
  if (op === 'ready') send('g.ready',fields,gp);
  else send('g.order',{op,...fields},gp);
}
function receive(msg, enter) {
  const gp = msg.gp || {};
  if (msg.rid !== undefined) {
    if (msg.rid !== pending?.rid) return;
    const t = pending.t;
    pending = null;
    if (msg.t === 'error') {
      text('note', '请求未完成 · '+(gp.reason || msg.code)+' '+(msg.message || ''));
      if (t === 'hello') {
        token = null;
        cursor = new ViewCursor();
        ws.close();
      }
    } else if (t === 'hello') {
      if (!gp.caps?.includes('garrison.v1')) {
        text('note','服务端没有启用 garrison.v1，请检查连接端口。');
        ws.close();
        return;
      }
      me = msg.playerId;
      token = msg.token;
      text('status','● 已连接');
      if (msg.resumed) cursor.expectSnapshot();
      else enter();
    } else if (t === 'room.leave') {
      selected = -1;
      cursor = new ViewCursor();
      text('note','');
      token = null;
      ws.close();
    } else if (t.startsWith('room.') || t === 'state.resync') {
      cursor.expectSnapshot(gp.roomId);
    }
  } else {
    const result = cursor.accept(msg);
    if (result === 'resync') {
      text('note','正在重建快照…');
      if (!pending) send('state.resync');
    } else if (result === 'snapshot') {
      text('note','');
      selected = -1;
    }
  }
  if (cursor.gap && !pending && msg.t !== 'error') send('state.resync');
  draw();
}
function connect(enter) {
  const name = el('name').value.trim();
  if (!name) return text('note','请先输入呼号。');
  if (!/^\d{1,5}$/.test(port) || +port<1 || +port>65535) return text('note','端口无效。');
  text('note','');
  text('status','连接中…');
  pending = {};
  const socket = ws = new WebSocket('ws://127.0.0.1:'+port+'/ws');
  let opened = false;
  socket.onopen = ()=>{
    opened = true;
    if (socket === ws) send('hello',token ? {name,token} : {name},{caps});
  };
  socket.onmessage = e=>{
    if (socket === ws) receive(JSON.parse(e.data), enter);
  };
  socket.onclose = ()=>{
    if (socket !== ws) return;
    pending = null;
    if (!cursor.active) {
      token = null;
      cursor = new ViewCursor();
    }
    text('status','未连接');
    if (token) text('note','连接已断开，请在 60 秒内恢复。不要刷新页面。');
    else if (!el('note').textContent && !opened) text('note','无法连接本机服务，请检查端口。');
    draw();
  };
  draw();
}
function enter(t) {
  const code = el('joinCode').value.trim();
  if (t !== 'room.create' && !code) return text('note','请输入房间码。');
  const action = ()=>send(t,t==='room.create' ? {mode:'garrison',players:+el('size').value} : {code});
  text('note','');
  if (token && ws.readyState === WebSocket.OPEN) action();
  else connect(action);
}
el('create').onclick = ()=>enter('room.create');
el('join').onclick = ()=>enter('room.join');
el('watch').onclick = ()=>enter('room.spectate');
el('retry').onclick = ()=>connect(()=>{});
el('leave').onclick = ()=>send('room.leave',{},{roomId:cursor.active.roomId});
el('sync').onclick = ()=>send('state.resync');
el('ready').onclick = ()=>order('ready',{ready:!cursor.active.private.ready});
el('sell').onclick = ()=>order('sell',{from:selected});
el('freeze').onclick = ()=>order('freeze',{value:!cursor.active.private.frozen});
el('reroll').onclick = ()=>order('reroll');
draw();
