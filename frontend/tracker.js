/* ShopEasy live order tracker: Flipkart-style stepper with polling. */
(() => {
'use strict';
const $ = (s, r = document) => r.querySelector(s);
const esc = s => String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
const inr = n => '\u20B9' + Number(n).toLocaleString('en-IN', { minimumFractionDigits: Number.isInteger(+n) ? 0 : 2, maximumFractionDigits: 2 });
const day = ts => new Date(ts * 1000).toLocaleDateString('en-IN', { weekday: 'short', day: 'numeric', month: 'short' });
const dayTime = ts => new Date(ts * 1000).toLocaleString('en-IN', { day: 'numeric', month: 'short', hour: 'numeric', minute: '2-digit' });
const SID = localStorage.getItem('shopeasy_sid') || '';
const POLL_MS = 15000;
const SUBTEXT = ['We have received your order.', 'Your item is packed and ready to leave the warehouse.', 'Your item is on its way to your city.', 'Your delivery partner is arriving today.', 'Your item has been delivered.'];

let currentId = '', timer = null, lastStage = -1;

function toast(msg, type = '') {
  const t = document.createElement('div'); t.className = 'toast ' + type; t.textContent = msg;
  $('#toasts').appendChild(t); setTimeout(() => t.remove(), 3500);
}
function setErr(msg) { $('#tid-err').textContent = msg; $('#tid').setAttribute('aria-invalid', msg ? 'true' : 'false'); }

async function fetchOrder(id) {
  let res;
  try { res = await fetch('/api/order/track?id=' + encodeURIComponent(id)); }
  catch (e) { $('#offline').hidden = false; throw Object.assign(new Error('offline'), { offline: true }); }
  $('#offline').hidden = true;
  let data = null; try { data = await res.json(); } catch (e) { /* ignore */ }
  if (!res.ok) throw Object.assign(new Error(res.status === 404 ? 'Invalid Tracking ID \u2014 Please check and try again' : (data && data.error) || 'Something went wrong. Please try again.'), { status: res.status });
  return data;
}

function render(o, first) {
  const pct = Math.round(o.stage / 4 * 100);
  const steps = o.timeline.map((s, i) => {
    const cls = s.done ? (i === o.stage ? 'done current' : 'done') : 'pending';
    return `<li class="st ${cls}" ${i === o.stage ? 'aria-current="step"' : ''}><div class="st-dot">${s.done ? '<svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="4" stroke-linecap="round" stroke-linejoin="round"><path d="M5 12.5l4.5 4.5L19 7.5"/></svg>' : ''}</div>
      <div><div class="st-name">${esc(s.name)}</div><div class="st-time">${s.done ? esc(dayTime(s.ts)) : 'Pending'}</div></div></li>`;
  }).join('');
  const delivered = o.stage === 4;
  const a = o.address;
  $('#result').innerHTML = `<section class="panel" aria-live="polite">
    <div class="trk-head"><div><div class="card-brand">Tracking ID</div><div class="trk-id">${esc(o.tracking_id)}</div></div>
      <span class="chip ${delivered ? 'done' : o.stage >= 2 ? 'transit' : ''}">${esc(o.stage_name)}</span></div>
    <div class="eta"><strong>${delivered ? 'Delivered on ' + esc(day(o.timeline[4].ts)) : 'Arriving ' + esc(day(o.eta_start)) + ' \u2013 ' + esc(day(o.eta_end))}</strong>
      <div>${esc(SUBTEXT[o.stage])}</div></div>
    <ol class="stepper" id="stepper" style="--p:${first ? 0 : pct}%;list-style:none;padding:0" aria-label="Delivery progress">${steps}</ol>
    ${o.route.length ? `<div class="card-brand" style="margin-top:14px">Shipping route from our Bengaluru centre \u00B7 ${o.distance_km} km</div><div class="route">${o.route.map((c, i) => (i ? '<i>\u2192</i>' : '') + `<span>${esc(c)}</span>`).join('')}</div>` : ''}
    <div class="live-note">${delivered ? '' : 'This page refreshes automatically every 15 seconds.'}</div></section>
    <section class="panel"><div class="kv"><div><h3>Delivery address</h3><strong>${esc(o.customer)}</strong> <span class="tag">${esc(a.type)}</span><br>${esc(a.line)}<br>${esc(a.locality)}, ${esc(a.city)}<br>${esc(a.state)} \u2013 ${esc(a.pincode)}<br>Phone ${esc(o.phone)}</div>
      <div><h3>Order summary</h3>Order placed ${esc(day(o.created))}<br>Items: ${o.items.reduce((n, i) => n + i.qty, 0)}<br>Total (COD): <strong>${inr(o.total)}</strong>${o.coupon ? `<br>Coupon: ${esc(o.coupon)}` : ''}</div></div></section>
    <section class="panel"><h2 class="panel-title">Items in this order</h2>${o.items.map(i => `<div class="line" style="grid-template-columns:64px 1fr;padding:10px 0"><img src="${esc(i.image)}" alt="" style="width:64px;height:48px"><div><div class="line-name">${esc(i.name)}</div><span class="card-brand">Qty ${i.qty} \u00B7 ${inr(i.price * i.qty)}</span></div></div>`).join('')}</section>`;
  if (first) requestAnimationFrame(() => requestAnimationFrame(() => { const s = $('#stepper'); if (s) s.style.setProperty('--p', pct + '%'); }));
  if (!first && o.stage !== lastStage && lastStage >= 0) toast('Update: ' + o.stage_name, 'ok');
  lastStage = o.stage;
}

async function track(id, { poll = false } = {}) {
  id = id.trim().toUpperCase(); setErr('');
  if (!poll) {
    if (!/^SHP-\d{4}-[A-Z0-9]{4}$/.test(id)) { $('#result').innerHTML = ''; setErr('Invalid Tracking ID \u2014 Please check and try again'); return; }
    $('#result').innerHTML = '<section class="panel"><div class="skel" style="height:26px;width:40%"></div><div class="skel" style="height:70px;margin-top:16px"></div><div class="skel" style="height:90px;margin-top:16px"></div></section>';
  }
  try {
    const o = await fetchOrder(id);
    const first = !poll || currentId !== id; currentId = id;
    if (first) lastStage = -1;
    render(o, first);
    history.replaceState(null, '', '?id=' + encodeURIComponent(id));
    clearTimeout(timer);
    if (o.stage < 4) timer = setTimeout(() => track(id, { poll: true }), POLL_MS);
  } catch (e) {
    if (e.offline) { clearTimeout(timer); timer = setTimeout(() => track(id, { poll: true }), 5000); return; }
    if (!poll) { $('#result').innerHTML = `<section class="panel empty"><h2>Order not found</h2><p>${esc(e.message)}</p></section>`; setErr(e.message); }
  }
}

async function loadRecent() {
  if (!SID) return;
  try {
    const res = await fetch('/api/orders', { headers: { 'X-Session': SID } }); if (!res.ok) return;
    const d = await res.json(); if (!d.orders.length) return;
    $('#recent').hidden = false;
    $('#recent-list').innerHTML = d.orders.slice(0, 6).map(o => `<button type="button" data-id="${esc(o.tracking_id)}"><span><strong>${esc(o.tracking_id)}</strong><br><span class="card-brand">${esc(day(o.created))} \u00B7 ${inr(o.total)}</span></span><span class="chip ${o.stage === 4 ? 'done' : ''}">${esc(o.stage_name)}</span></button>`).join('');
  } catch (e) { /* non-critical */ }
}

$('#track-form').addEventListener('submit', e => { e.preventDefault(); track($('#tid').value); });
$('#tid').addEventListener('input', e => { e.target.value = e.target.value.toUpperCase().replace(/[^A-Z0-9-]/g, ''); });
$('#recent-list').addEventListener('click', e => { const b = e.target.closest('[data-id]'); if (b) { $('#tid').value = b.dataset.id; track(b.dataset.id); window.scrollTo({ top: 0, behavior: 'smooth' }); } });
$('#offline-retry').onclick = () => { if (currentId) track(currentId, { poll: true }); };
document.addEventListener('visibilitychange', () => { if (!document.hidden && currentId) track(currentId, { poll: true }); });

const initial = new URLSearchParams(location.search).get('id');
if (initial) { $('#tid').value = initial.toUpperCase(); track(initial); }
loadRecent();
})();
