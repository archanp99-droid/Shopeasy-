/* ShopEasy storefront: catalog, search, cart, address checkout, orders, admin. Vanilla ES6+. */
(() => {
'use strict';

/* ---------- helpers ---------- */
const $ = (s, r = document) => r.querySelector(s);
const $$ = (s, r = document) => [...r.querySelectorAll(s)];
const esc = s => String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
const inr = n => '\u20B9' + Number(n).toLocaleString('en-IN', { minimumFractionDigits: Number.isInteger(+n) ? 0 : 2, maximumFractionDigits: 2 });
const fmtDay = ts => new Date(ts * 1000).toLocaleDateString('en-IN', { weekday: 'short', day: 'numeric', month: 'short' });
const ICON = {
  search: '<svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.4" stroke-linecap="round"><circle cx="11" cy="11" r="7"/><path d="M20 20l-4-4"/></svg>',
  cart: '<svg width="88" height="88" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><circle cx="9" cy="20" r="1.5"/><circle cx="18" cy="20" r="1.5"/><path d="M2 3h3l2.6 12.2a1 1 0 0 0 1 .8h8.9a1 1 0 0 0 1-.8L20 7H6"/></svg>',
  box: '<svg width="88" height="88" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"><path d="M21 8l-9-5-9 5v8l9 5 9-5z"/><path d="M3 8l9 5 9-5M12 13v8"/></svg>',
  tick: '<svg width="40" height="40" viewBox="0 0 24 24" fill="none" stroke="#fff" stroke-width="3" stroke-linecap="round" stroke-linejoin="round"><path d="M5 12.5l4.5 4.5L19 7.5"/></svg>'
};

let SID = localStorage.getItem('shopeasy_sid');
if (!SID || !/^[A-Za-z0-9_-]{12,39}$/.test(SID)) {
  SID = [...crypto.getRandomValues(new Uint8Array(16))].map(b => b.toString(16).padStart(2, '0')).join('');
  localStorage.setItem('shopeasy_sid', SID);
}

const state = { cat: 'All', q: '', sort: '', cats: [], cart: null, coupon: '', lastOrder: null, nav: 0 };

/* ---------- api ---------- */
function showOffline(on, msg) {
  $('#offline').hidden = !on;
  if (msg) $('#offline-msg').textContent = msg;
}
async function api(path, { method = 'GET', body, headers = {} } = {}) {
  let res;
  try {
    res = await fetch(path, { method, headers: { 'X-Session': SID, ...(body ? { 'Content-Type': 'application/json' } : {}), ...headers }, body: body ? JSON.stringify(body) : undefined });
  } catch (e) {
    showOffline(true, 'You are offline or the server is not reachable.');
    const err = new Error('Network problem. Check your connection and retry.'); err.status = 0; throw err;
  }
  showOffline(false);
  let data = null;
  try { data = await res.json(); } catch (e) { /* non-JSON */ }
  if (!res.ok) {
    const err = new Error(res.status >= 500 ? 'Something went wrong on our side. Please try again.' : (data && data.error) || 'Request failed');
    err.status = res.status; err.fields = data && data.fields; throw err;
  }
  return data;
}

/* ---------- toast ---------- */
function toast(msg, type = '', action) {
  const t = document.createElement('div'); t.className = 'toast ' + type;
  t.innerHTML = `<span>${esc(msg)}</span>` + (action ? `<button type="button">${esc(action.label)}</button>` : '');
  if (action) $('button', t).onclick = () => { action.fn(); t.remove(); };
  $('#toasts').appendChild(t);
  setTimeout(() => t.remove(), action ? 5000 : 3000);
}

/* ---------- product rendering ---------- */
const ratingCls = r => r >= 4 ? '' : r >= 3 ? 'mid' : 'low';
const ratingBadge = r => `<span class="rating ${ratingCls(r)}">${r.toFixed(1)} \u2605</span>`;
function priceRow(p) {
  return `<div class="price-row"><span class="price">${inr(p.price)}</span>` +
    (p.discount_pct ? `<span class="mrp">${inr(p.original_price)}</span><span class="off">${p.discount_pct}% off</span>` : '') + '</div>';
}
function cardHTML(p) {
  const stock = p.stock === 0 ? '<span class="oos">Out of stock</span>' : p.stock <= 10 ? `<span class="low-stock">Only ${p.stock} left</span>` : '';
  return `<button class="card" type="button" data-pid="${p.id}" aria-label="${esc(p.name)}, ${inr(p.price)}">
    <div class="card-img"><img src="${esc(p.image)}" alt="" loading="lazy" width="400" height="300"></div>
    <div class="card-body"><span class="card-brand">${esc(p.brand)}</span><span class="card-name">${esc(p.name)}</span>
    ${ratingBadge(p.rating)}${priceRow(p)}${stock}</div></button>`;
}
const skeletons = n => '<div class="grid">' + '<div class="skel-card"><div class="skel"></div><div class="skel skel-line"></div><div class="skel skel-line" style="width:60%"></div><div class="skel skel-line" style="width:40%"></div></div>'.repeat(n) + '</div>';

/* ---------- cart state ---------- */
function setCart(c) {
  state.cart = c;
  const b = $('#cart-badge'); b.hidden = !c.qty_total; b.textContent = c.qty_total;
}
async function loadCart() {
  const c = await api('/api/cart' + (state.coupon ? '?coupon=' + encodeURIComponent(state.coupon) : ''));
  setCart(c); return c;
}
async function cartAction(body, quiet) {
  try {
    const c = await api('/api/cart', { method: 'POST', body: { ...body, coupon: state.coupon } });
    setCart(c); return c;
  } catch (e) { if (!quiet) toast(e.message, 'err'); return null; }
}

/* ---------- routing ---------- */
let routeToken = 0;
function route() {
  closeModal(); closeDrawer(); hideSuggest();
  const h = location.hash || '#/'; const token = ++routeToken;
  const [, a, b] = h.split('/');
  const view = $('#view');
  const done = () => { if (token === routeToken) { view.focus({ preventScroll: true }); window.scrollTo(0, 0); } };
  let p;
  switch (a) {
    case 'cart': p = viewCart(token); break;
    case 'checkout': p = viewCheckout(token); break;
    case 'orders': p = viewOrders(token); break;
    case 'admin': p = viewAdmin(token); break;
    case 'done': p = viewDone(decodeURIComponent(b || ''), token); break;
    case 'c': state.cat = decodeURIComponent(b || 'All'); state.q = ''; p = viewStore(token); break;
    case 's': state.q = decodeURIComponent(b || ''); state.cat = 'All'; p = viewStore(token); break;
    default: state.cat = 'All'; state.q = ''; p = viewStore(token);
  }
  paintCats();
  $('#search-input').value = a === 's' ? state.q : '';
  Promise.resolve(p).then(done);
}
const stale = t => t !== routeToken;

/* ---------- categories ---------- */
async function loadCats() {
  try { state.cats = (await api('/api/categories')).categories; } catch (e) { state.cats = ['Mobiles', 'Electronics', 'Fashion', 'Home', 'Appliances']; }
  paintCats();
}
function paintCats() {
  const all = ['All', ...state.cats], onStore = !location.hash || location.hash === '#/' || /^#\/(c|s)\//.test(location.hash);
  $('#catbar').innerHTML = all.map(c => `<a href="${c === 'All' ? '#/' : '#/c/' + encodeURIComponent(c)}" ${onStore && !state.q && state.cat === c ? 'aria-current="true"' : ''}>${esc(c)}</a>`).join('');
  $('#drawer-cats').innerHTML = all.map(c => `<a href="${c === 'All' ? '#/' : '#/c/' + encodeURIComponent(c)}">${esc(c)}</a>`).join('');
}

/* ---------- store view ---------- */
async function viewStore(token) {
  const view = $('#view');
  const title = state.q ? `Results for \u201C${esc(state.q)}\u201D` : state.cat === 'All' ? 'All products' : esc(state.cat);
  document.title = (state.q || state.cat === 'All' ? 'ShopEasy \u2013 Online Shopping' : state.cat + ' \u2013 ShopEasy');
  const promo = (!state.q && state.cat === 'All') ? `<div class="promo" aria-label="Offers">
    <div class="promo-card"><strong>Code SAVE10</strong><span>10% off on orders above \u20B9999 (up to \u20B91,000)</span></div>
    <div class="promo-card alt"><strong>Code FLAT200</strong><span>\u20B9200 off on orders above \u20B91,999</span></div>
    <div class="promo-card green"><strong>Code NEWUSER</strong><span>5% off on your first order (up to \u20B9500)</span></div></div>` : '';
  view.innerHTML = `${promo}<div class="toolbar"><h1>${title}<small id="count"></small></h1>
    <label class="sortbox">Sort by <select id="sort"><option value="">Relevance</option><option value="price_asc">Price: Low to High</option><option value="price_desc">Price: High to Low</option><option value="rating">Rating</option></select></label></div>
    <div id="results">${skeletons(10)}</div><div id="recent"></div>`;
  $('#sort').value = state.sort;
  $('#sort').onchange = e => { state.sort = e.target.value; viewStore(++routeToken); };
  try {
    const qs = new URLSearchParams(); if (state.q) qs.set('q', state.q); if (state.cat !== 'All') qs.set('category', state.cat); if (state.sort) qs.set('sort', state.sort);
    const data = await api('/api/products?' + qs);
    if (stale(token) && token !== routeToken) return;
    $('#count').textContent = `(${data.count} ${data.count === 1 ? 'item' : 'items'})`;
    $('#results').innerHTML = data.count ? `<div class="grid">${data.products.map(cardHTML).join('')}</div>` :
      `<div class="panel empty">${ICON.cart}<h2>No products found</h2><p>Check the spelling or try a broader search term such as a brand or category.</p><a class="btn btn-blue" href="#/">Browse all products</a></div>`;
  } catch (e) { if (!stale(token)) $('#results').innerHTML = errorPanel(e); return; }
  loadRecent(token);
}
function errorPanel(e) {
  return `<div class="panel empty"><h2>We could not load this page</h2><p>${esc(e.message)}</p><button class="btn btn-blue" type="button" data-act="retry">Try again</button></div>`;
}
async function loadRecent(token) {
  try {
    const h = await api('/api/history');
    if (token !== routeToken || !h.count) return;
    $('#recent').innerHTML = `<div class="toolbar" style="margin-top:16px"><h1>Recently viewed</h1></div><div class="grid">${h.products.slice(0, 5).map(cardHTML).join('')}</div>`;
  } catch (e) { /* non-critical */ }
}

/* ---------- product modal ---------- */
let lastFocus = null;
async function openProduct(id) {
  lastFocus = document.activeElement;
  $('#modal').hidden = false; document.body.style.overflow = 'hidden';
  $('#modal-body').innerHTML = '<div class="pd"><div class="skel" style="aspect-ratio:4/3"></div><div class="pd-info"><div class="skel skel-line" style="height:24px;margin:0"></div><div class="skel skel-line" style="margin:0;width:50%"></div></div></div>';
  try {
    const p = await api('/api/product?id=' + id);
    const oos = p.stock === 0;
    $('#modal-body').innerHTML = `<div class="pd"><div class="pd-img"><img src="${esc(p.image)}" alt="${esc(p.name)}"></div>
      <div class="pd-info"><span class="card-brand">${esc(p.brand)} \u00B7 ${esc(p.category)}</span><h2 id="modal-title">${esc(p.name)}</h2>
      <div>${ratingBadge(p.rating)}</div>
      <div class="price-row"><span class="pd-price">${inr(p.price)}</span>${p.discount_pct ? `<span class="mrp" style="font-size:16px">${inr(p.original_price)}</span><span class="off" style="font-size:15px">${p.discount_pct}% off</span>` : ''}</div>
      <p style="margin:0">${esc(p.description)}</p>
      <div>${oos ? '<span class="oos">Currently out of stock</span>' : p.stock <= 10 ? `<span class="low-stock">Hurry, only ${p.stock} left</span>` : '<span class="free">In stock</span>'}</div>
      <ul class="perks"><li>Free delivery on orders above \u20B9499</li><li>7-day replacement policy</li><li>Live order tracking after you buy</li></ul>
      <div class="pd-actions"><button class="btn btn-cart" type="button" data-act="add" data-id="${p.id}" ${oos ? 'disabled' : ''}>Add to cart</button>
      <button class="btn btn-buy" type="button" data-act="buy" data-id="${p.id}" ${oos ? 'disabled' : ''}>Buy now</button></div></div></div>`;
    $('#modal-close').focus();
  } catch (e) { $('#modal-body').innerHTML = `<div class="empty"><h2>Product unavailable</h2><p>${esc(e.message)}</p></div>`; }
}
function closeModal() {
  if ($('#modal').hidden) return;
  $('#modal').hidden = true; document.body.style.overflow = '';
  if (lastFocus && document.contains(lastFocus)) lastFocus.focus();
}

/* ---------- cart view ---------- */
function priceDetails(c) {
  const t = c.totals;
  return `<div class="rows"><div><span>Price (${c.qty_total} ${c.qty_total === 1 ? 'item' : 'items'})</span><span>${inr(t.mrp_total)}</span></div>
    <div><span>Discount</span><span class="free">\u2212 ${inr(t.savings)}</span></div>
    ${t.discount ? `<div><span>Coupon discount</span><span class="free">\u2212 ${inr(t.discount)}</span></div>` : ''}
    <div><span>GST (${t.gst_rate}%)</span><span>${inr(t.gst)}</span></div>
    <div><span>Delivery charges</span>${t.delivery ? `<span>${inr(t.delivery)}</span>` : '<span class="free">Free</span>'}</div>
    <div class="total"><span>Total amount</span><span>${inr(t.total)}</span></div></div>
    <div class="saving">You will save ${inr(t.savings + t.discount)} on this order</div>`;
}
async function viewCart(token) {
  document.title = 'My Cart \u2013 ShopEasy';
  const view = $('#view'); view.innerHTML = skeletons(2);
  let c; try { c = await loadCart(); } catch (e) { if (!stale(token)) view.innerHTML = errorPanel(e); return; }
  if (stale(token)) return;
  paintCart(c);
}
function paintCart(c) {
  const view = $('#view');
  const undo = c.can_undo ? `<div class="undo-bar" role="status"><span>Item removed from your cart.</span><button class="link-btn" type="button" data-act="undo">Undo</button></div>` : '';
  if (!c.count) {
    view.innerHTML = `${undo}<div class="panel empty">${ICON.cart}<h2>Your cart is empty</h2><p>Add items you love and they will show up here.</p><a class="btn btn-blue" href="#/">Shop now</a></div>`;
    return;
  }
  const lines = c.items.map(({ product: p, qty, line_total }) => `<div class="line"><a href="#/" data-pid="${p.id}" class="open-p"><img src="${esc(p.image)}" alt=""></a>
    <div><div class="line-name">${esc(p.name)}</div><div class="card-brand">${esc(p.brand)}</div>
    <div class="price-row"><span class="price">${inr(line_total)}</span>${p.discount_pct ? `<span class="mrp">${inr(p.original_price * qty)}</span><span class="off">${p.discount_pct}% off</span>` : ''}</div>
    <div class="line-actions"><div class="stepper-qty"><button type="button" data-act="dec" data-id="${p.id}" aria-label="Decrease quantity of ${esc(p.name)}">\u2212</button><span aria-live="polite">${qty}</span>
    <button type="button" data-act="inc" data-id="${p.id}" aria-label="Increase quantity of ${esc(p.name)}" ${qty >= Math.min(10, p.stock) ? 'disabled' : ''}>+</button></div>
    <button class="text-btn" type="button" data-act="remove" data-id="${p.id}">Remove</button></div></div></div>`).join('');
  const cmsg = state.coupon ? `<div class="coupon-msg ${c.coupon_ok ? 'ok' : 'bad'}">${esc(c.coupon_message)}</div>` : '';
  view.innerHTML = `${undo}<div class="two-col"><section class="panel" aria-label="Cart items"><div class="panel-head">My Cart (${c.qty_total})</div>${lines}
    <div style="text-align:right;padding-top:12px" class="hide-mobile"><a class="btn btn-buy" href="#/checkout">Place order</a></div></section>
    <aside class="panel sticky" aria-label="Price details"><div class="panel-title" style="color:var(--muted)">PRICE DETAILS</div>${priceDetails(c)}
    <form class="coupon" id="coupon-form"><input id="coupon" placeholder="Coupon code" maxlength="16" value="${esc(state.coupon)}" aria-label="Coupon code" autocomplete="off"><button class="btn btn-blue btn-sm" type="submit">Apply</button></form>${cmsg}</aside></div>
    <div class="mobile-bar"><div class="mb-total"><small>Total</small>${inr(c.totals.total)}</div><a class="btn btn-buy" href="#/checkout">Place order</a></div>`;
  $('#coupon-form').onsubmit = async e => {
    e.preventDefault(); state.coupon = $('#coupon').value.trim().toUpperCase();
    try { paintCart(await loadCart()); } catch (err) { toast(err.message, 'err'); }
  };
}

/* ---------- checkout view ---------- */
const FIELDS = ['name', 'phone', 'pincode', 'locality', 'address', 'city', 'state'];
async function viewCheckout(token) {
  document.title = 'Checkout \u2013 ShopEasy';
  const view = $('#view'); view.innerHTML = skeletons(2);
  let c, addrs;
  try { [c, addrs] = await Promise.all([loadCart(), api('/api/addresses')]); } catch (e) { if (!stale(token)) view.innerHTML = errorPanel(e); return; }
  if (stale(token)) return;
  if (!c.count) { location.hash = '#/cart'; return; }
  const saved = addrs.addresses;
  const savedHTML = saved.length ? `<div class="saved" role="radiogroup" aria-label="Saved addresses">${saved.map((a, i) => `<label><input type="radio" name="addr" value="${i}" ${i === 0 ? 'checked' : ''}>
      <span><strong>${esc(a.name)}</strong> <span class="tag">${esc(a.type)}</span> <strong>${esc(a.phone)}</strong><br>${esc(a.address)}, ${esc(a.locality)}, ${esc(a.city)}, ${esc(a.state)} \u2013 <strong>${esc(a.pincode)}</strong></span></label>`).join('')}
    <label><input type="radio" name="addr" value="new"><span><strong>Add a new address</strong></span></label></div>` : '';
  const items = c.items.map(({ product: p, qty }) => `<div class="line" style="grid-template-columns:64px 1fr;padding:10px 0"><img src="${esc(p.image)}" alt="" style="width:64px;height:48px"><div><div class="line-name">${esc(p.name)}</div><span class="card-brand">Qty ${qty} \u00B7 ${inr(p.price * qty)}</span></div></div>`).join('');
  view.innerHTML = `<div class="two-col"><div>
    <section class="panel"><h2 class="step-title"><span class="step-num">1</span>Delivery address</h2>${savedHTML}
    <form id="addr-form" novalidate ${saved.length ? 'hidden' : ''}>
      <div class="form-grid">
        <div class="field"><label for="f-name">Full name</label><input id="f-name" name="name" autocomplete="name" maxlength="60"><p class="field-err" data-for="name"></p></div>
        <div class="field"><label for="f-phone">10-digit mobile number</label><input id="f-phone" name="phone" inputmode="numeric" autocomplete="tel-national" maxlength="10"><p class="field-err" data-for="phone"></p></div>
        <div class="field"><label for="f-pincode">Pincode</label><input id="f-pincode" name="pincode" inputmode="numeric" autocomplete="postal-code" maxlength="6"><p class="field-err" data-for="pincode"></p><p class="hint" id="pin-hint" hidden></p></div>
        <div class="field"><label for="f-locality">Locality</label><input id="f-locality" name="locality" maxlength="60"><p class="field-err" data-for="locality"></p></div>
        <div class="field full"><label for="f-address">Address (house no., building, street, area)</label><textarea id="f-address" name="address" rows="3" maxlength="180" autocomplete="street-address"></textarea><p class="field-err" data-for="address"></p></div>
        <div class="field"><label for="f-city">City / district / town</label><input id="f-city" name="city" maxlength="40"><p class="field-err" data-for="city"></p></div>
        <div class="field"><label for="f-state">State</label><input id="f-state" name="state" maxlength="40"><p class="field-err" data-for="state"></p></div>
        <div class="field full"><label>Address type</label><div class="radio-row"><label><input type="radio" name="type" value="Home" checked> Home</label><label><input type="radio" name="type" value="Work"> Work</label></div><p class="field-err" data-for="type"></p></div>
        <div class="full"><label class="check"><input type="checkbox" id="save-addr" checked> Save this address for next time</label></div>
      </div></form></section>
    <section class="panel"><h2 class="step-title"><span class="step-num">2</span>Order summary</h2>${items}</section>
    <section class="panel"><h2 class="step-title"><span class="step-num">3</span>Payment</h2><p style="margin:0">Cash on delivery. Pay when your order arrives.</p></section></div>
    <aside class="panel sticky"><div class="panel-title" style="color:var(--muted)">PRICE DETAILS</div>${priceDetails(c)}
      ${state.coupon && c.coupon_ok ? `<div class="coupon-msg ok">${esc(c.coupon_message)}</div>` : ''}
      <button class="btn btn-buy btn-block hide-mobile" type="button" data-act="place" style="margin-top:16px">Place order</button></aside></div>
    <div class="mobile-bar"><div class="mb-total"><small>Total</small>${inr(c.totals.total)}</div><button class="btn btn-buy" type="button" data-act="place">Place order</button></div>`;
  state.saved = saved;
  $$('input[name=addr]').forEach(r => r.onchange = () => { $('#addr-form').hidden = r.value !== 'new'; });
  const pin = $('#f-pincode'); let pinTimer;
  pin.oninput = () => {
    pin.value = pin.value.replace(/\D/g, ''); clearTimeout(pinTimer); $('#pin-hint').hidden = true;
    if (pin.value.length === 6) pinTimer = setTimeout(lookupPin, 150);
  };
  $('#f-phone').oninput = e => { e.target.value = e.target.value.replace(/\D/g, ''); };
}
async function lookupPin() {
  const pin = $('#f-pincode').value, hint = $('#pin-hint');
  try {
    const d = await api('/api/pincode?pin=' + pin);
    if (!$('#f-city').value) $('#f-city').value = d.city;
    if (!$('#f-state').value) $('#f-state').value = d.state;
    setFieldErr('pincode', ''); hint.hidden = false; hint.textContent = `Delivers to ${d.city}, ${d.state}. Usually ${d.eta_days} ${d.eta_days === 1 ? 'day' : 'days'}.`;
  } catch (e) { setFieldErr('pincode', e.message); }
}
function setFieldErr(name, msg) {
  const p = $(`[data-for="${name}"]`); if (!p) return; p.textContent = msg; p.closest('.field').classList.toggle('err', !!msg);
}
function readAddress() {
  const sel = $('input[name=addr]:checked');
  if (sel && sel.value !== 'new') return { saved: true, data: { ...state.saved[+sel.value] } };
  const d = {}; FIELDS.forEach(f => d[f] = $('#f-' + f).value.trim());
  d.type = ($('input[name=type]:checked') || {}).value || 'Home';
  return { saved: false, data: d };
}
function validateAddress(d) {
  const e = {};
  if (d.name.length < 2) e.name = 'Enter the full name of the receiver';
  if (!/^\d{10}$/.test(d.phone)) e.phone = 'Enter a valid 10-digit mobile number';
  if (!/^\d{6}$/.test(d.pincode)) e.pincode = 'Enter a valid 6-digit pincode';
  if (d.locality.length < 2) e.locality = 'Enter your locality or area';
  if (d.address.length < 5) e.address = 'Enter the full street address (house no., building, street)';
  return e;
}
async function placeOrder(btn) {
  const { saved, data } = readAddress();
  FIELDS.forEach(f => setFieldErr(f, ''));
  if (!saved) {
    const errs = validateAddress(data);
    if (Object.keys(errs).length) {
      Object.entries(errs).forEach(([k, m]) => setFieldErr(k, m));
      const first = $('.field.err input, .field.err textarea'); if (first) first.focus();
      toast('Please fix the highlighted fields', 'err'); return;
    }
  }
  $$('[data-act=place]').forEach(b => { b.disabled = true; b.textContent = 'Placing order\u2026'; });
  try {
    const r = await api('/api/checkout', { method: 'POST', body: { ...data, coupon: state.coupon, save_address: !saved && $('#save-addr').checked } });
    state.lastOrder = r.order; state.coupon = ''; setCart({ qty_total: 0 });
    location.hash = '#/done/' + encodeURIComponent(r.order.tracking_id);
  } catch (e) {
    $$('[data-act=place]').forEach(b => { b.disabled = false; b.textContent = 'Place order'; });
    if (e.fields) { Object.entries(e.fields).forEach(([k, m]) => setFieldErr(k, m)); const f = $('.field.err input, .field.err textarea'); if (f) f.focus(); }
    toast(e.message, 'err');
  }
}

/* ---------- confirmation ---------- */
async function viewDone(tid, token) {
  document.title = 'Order placed \u2013 ShopEasy';
  const view = $('#view'); let o = state.lastOrder && state.lastOrder.tracking_id === tid ? state.lastOrder : null;
  if (!o) { try { o = await api('/api/order/track?id=' + encodeURIComponent(tid)); } catch (e) { if (!stale(token)) view.innerHTML = `<div class="panel empty">${ICON.box}<h2>Order not found</h2><p>${esc(e.message)}</p><a class="btn btn-blue" href="#/orders">My orders</a></div>`; return; } }
  if (stale(token)) return;
  view.innerHTML = `<section class="panel success"><div class="tick">${ICON.tick}</div><h1>Order placed successfully</h1>
    <p style="margin:0">Thank you, ${esc(o.customer)}. We will notify you at every step.</p>
    <div class="tracking-chip" id="tchip">${esc(o.tracking_id)}</div><div><button class="btn btn-ghost btn-sm" type="button" data-act="copy" data-v="${esc(o.tracking_id)}">Copy tracking ID</button></div>
    <p>Estimated delivery: <strong>${fmtDay(o.eta_start)} \u2013 ${fmtDay(o.eta_end)}</strong> to ${esc(o.address.city)} (${esc(o.address.pincode)})</p>
    <p>Total payable on delivery: <strong>${inr(o.total)}</strong></p>
    <div style="display:flex;gap:10px;justify-content:center;flex-wrap:wrap;margin-top:18px"><a class="btn btn-blue" href="/track.html?id=${encodeURIComponent(o.tracking_id)}">Track order</a><a class="btn btn-ghost" href="#/">Continue shopping</a></div></section>`;
}

/* ---------- my orders ---------- */
const stageChip = o => `<span class="chip ${o.stage === 4 ? 'done' : o.stage >= 2 ? 'transit' : ''}">${esc(o.stage_name)}</span>`;
async function viewOrders(token) {
  document.title = 'My Orders \u2013 ShopEasy';
  const view = $('#view'); view.innerHTML = skeletons(2);
  let d; try { d = await api('/api/orders'); } catch (e) { if (!stale(token)) view.innerHTML = errorPanel(e); return; }
  if (stale(token)) return;
  if (!d.orders.length) { view.innerHTML = `<div class="panel empty">${ICON.box}<h2>No orders yet</h2><p>When you place an order, it will appear here so you can track it.</p><a class="btn btn-blue" href="#/">Start shopping</a></div>`; return; }
  view.innerHTML = `<div class="wrap" style="padding:0"><h1>My orders</h1>` + d.orders.map(o => `<article class="panel order-card">
    <div class="order-top"><div><strong>${esc(o.tracking_id)}</strong><div class="card-brand">Placed ${fmtDay(o.created)} \u00B7 ${inr(o.total)}</div></div>${stageChip(o)}</div>
    <div class="order-items">${o.items.map(i => `<img src="${esc(i.image)}" alt="${esc(i.name)}" title="${esc(i.name)} \u00D7 ${i.qty}">`).join('')}</div>
    <div><a class="btn btn-blue btn-sm" href="/track.html?id=${encodeURIComponent(o.tracking_id)}">Track order</a></div></article>`).join('') + '</div>';
}

/* ---------- admin ---------- */
const adminKey = () => sessionStorage.getItem('shopeasy_admin') || '';
const NEXT = ['Pack order', 'Mark shipped', 'Out for delivery', 'Mark delivered'];
async function viewAdmin(token, err) {
  document.title = 'Admin \u2013 ShopEasy';
  const view = $('#view');
  if (!adminKey()) {
    view.innerHTML = `<div class="wrap" style="padding:0"><section class="panel"><h1>Admin sign in</h1><p style="margin-top:0;color:var(--muted)">Enter the admin key to manage orders and stock.</p>
      <form id="admin-form" class="track-form"><input id="akey" type="password" placeholder="Admin key" aria-label="Admin key" autocomplete="off" style="text-transform:none;letter-spacing:0"><button class="btn btn-blue" type="submit">Sign in</button></form>
      <p class="field-err">${esc(err || '')}</p></section></div>`;
    $('#admin-form').onsubmit = e => { e.preventDefault(); sessionStorage.setItem('shopeasy_admin', $('#akey').value.trim()); viewAdmin(routeToken); };
    return;
  }
  view.innerHTML = skeletons(2);
  let d;
  try { d = await api('/api/admin/orders', { headers: { 'X-Admin-Key': adminKey() } }); }
  catch (e) { if (e.status === 401) { sessionStorage.removeItem('shopeasy_admin'); return viewAdmin(token, 'That admin key was not accepted.'); } if (!stale(token)) view.innerHTML = errorPanel(e); return; }
  if (stale(token)) return;
  const rows = d.orders.map(o => `<tr><td><strong>${esc(o.tracking_id)}</strong></td><td>${esc(o.customer)}</td><td>${stageChip(o)}</td><td>${inr(o.total)}</td><td>${fmtDay(o.created)}</td>
    <td>${o.stage < 4 ? `<button class="btn btn-blue btn-sm" type="button" data-act="advance" data-t="${esc(o.tracking_id)}">${NEXT[o.stage]}</button>` : '<span class="free">Complete</span>'}</td></tr>`).join('');
  view.innerHTML = `<div class="wrap" style="max-width:1100px;padding:0"><div style="display:flex;justify-content:space-between;align-items:center;gap:10px;flex-wrap:wrap"><h1>Fulfilment dashboard</h1><button class="link-btn" type="button" data-act="admin-out">Sign out</button></div>
    <section class="panel"><h2 class="panel-title">Order queue (first in, first out): ${d.queue_size} waiting</h2>
    ${d.queue_size ? `<div class="queue">${d.queue.map(t => `<span>${esc(t)}</span>`).join('')}</div>` : '<p style="color:var(--muted)">No orders are waiting to be packed.</p>'}
    <button class="btn btn-buy btn-sm" type="button" data-act="process-next" ${d.queue_size ? '' : 'disabled'}>Pack next order in queue</button></section>
    <section class="panel"><h2 class="panel-title">Orders</h2>${d.orders.length ? `<div class="table-wrap"><table><thead><tr><th>Tracking ID</th><th>Customer</th><th>Status</th><th>Total</th><th>Placed</th><th>Action</th></tr></thead><tbody>${rows}</tbody></table></div>` : '<p style="color:var(--muted)">No orders have been placed yet.</p>'}</section>
    <section class="panel"><h2 class="panel-title">Inventory</h2><div class="table-wrap"><table><thead><tr><th>ID</th><th>Product</th><th>Stock</th><th></th></tr></thead><tbody>${d.products.map(p => `<tr><td>${p.id}</td><td style="white-space:normal">${esc(p.name)}</td><td><input class="stock-in" type="number" min="0" max="100000" value="${p.stock}" id="stk-${p.id}" aria-label="Stock for ${esc(p.name)}"></td><td><button class="btn btn-ghost btn-sm" type="button" data-act="stock" data-id="${p.id}">Save</button></td></tr>`).join('')}</tbody></table></div></section></div>`;
}
const adminCall = (path, body) => api(path, { method: 'POST', body, headers: { 'X-Admin-Key': adminKey() } });

/* ---------- search suggestions ---------- */
let sugTimer, sugIdx = -1;
const hideSuggest = () => { const s = $('#suggest'); s.hidden = true; s.innerHTML = ''; sugIdx = -1; };
async function showSuggest(q) {
  try {
    const d = await api('/api/suggest?q=' + encodeURIComponent(q));
    if ($('#search-input').value.trim() !== q) return;
    if (!d.suggestions.length) return hideSuggest();
    const s = $('#suggest'); s.hidden = false; sugIdx = -1;
    s.innerHTML = d.suggestions.map((t, i) => `<li role="option" id="sg-${i}" data-q="${esc(t)}">${ICON.search}<span>${esc(t)}</span></li>`).join('');
  } catch (e) { hideSuggest(); }
}
function goSearch(q) { hideSuggest(); q = q.trim(); if (q) location.hash = '#/s/' + encodeURIComponent(q); }

/* ---------- events ---------- */
function openDrawer() { $('#drawer').classList.add('open'); $('#drawer').setAttribute('aria-hidden', 'false'); $('#scrim').hidden = false; $('#menu-btn').setAttribute('aria-expanded', 'true'); }
function closeDrawer() { $('#drawer').classList.remove('open'); $('#drawer').setAttribute('aria-hidden', 'true'); $('#scrim').hidden = true; $('#menu-btn').setAttribute('aria-expanded', 'false'); }

document.addEventListener('click', async e => {
  const t = e.target.closest('[data-act],[data-pid],.suggest li,#scrim,#modal,#modal-close,#menu-btn');
  if (!t) { if (!e.target.closest('.search')) hideSuggest(); return; }
  if (t.id === 'menu-btn') return openDrawer();
  if (t.id === 'scrim') return closeDrawer();
  if (t.id === 'modal-close' || t === $('#modal') && e.target === t) return closeModal();
  if (t.matches('.suggest li')) { $('#search-input').value = t.dataset.q; return goSearch(t.dataset.q); }
  if (t.dataset.pid && !t.dataset.act) { e.preventDefault(); return openProduct(t.dataset.pid); }
  const id = +t.dataset.id;
  switch (t.dataset.act) {
    case 'add': {
      const c = await cartAction({ action: 'add', product_id: id, qty: 1 });
      if (c) { closeModal(); toast('Added to cart', 'ok', { label: 'View cart', fn: () => { location.hash = '#/cart'; } }); }
      break;
    }
    case 'buy': { const c = await cartAction({ action: 'add', product_id: id, qty: 1 }); if (c) { closeModal(); location.hash = '#/checkout'; } break; }
    case 'inc': case 'dec': case 'remove': case 'undo': { const c = await cartAction({ action: t.dataset.act, product_id: id }); if (c) paintCart(c); break; }
    case 'place': placeOrder(t); break;
    case 'retry': route(); break;
    case 'copy': try { await navigator.clipboard.writeText(t.dataset.v); toast('Tracking ID copied', 'ok'); } catch (err) { toast('Select and copy the ID manually', 'err'); } break;
    case 'admin-out': sessionStorage.removeItem('shopeasy_admin'); viewAdmin(routeToken); break;
    case 'advance': case 'process-next': {
      try {
        const r = t.dataset.act === 'advance' ? await adminCall('/api/admin/update-status', { tracking_id: t.dataset.t }) : await adminCall('/api/admin/process-next', {});
        toast(`${r.order.tracking_id} is now ${r.order.stage_name}`, 'ok');
      } catch (err) { toast(err.message, 'err'); }
      viewAdmin(routeToken); break;
    }
    case 'stock': {
      try { const r = await adminCall('/api/admin/stock', { product_id: id, stock: parseInt($('#stk-' + id).value, 10) }); toast(`Stock updated to ${r.stock}`, 'ok'); }
      catch (err) { toast(err.message, 'err'); }
      break;
    }
  }
});
document.addEventListener('keydown', e => {
  if (e.key === 'Escape') { closeModal(); closeDrawer(); hideSuggest(); }
  if (!$('#modal').hidden && e.key === 'Tab') {            /* keep focus inside the dialog */
    const f = $$('button:not([disabled]),a[href]', $('#modal')); if (!f.length) return;
    const first = f[0], last = f[f.length - 1];
    if (e.shiftKey && document.activeElement === first) { e.preventDefault(); last.focus(); }
    else if (!e.shiftKey && document.activeElement === last) { e.preventDefault(); first.focus(); }
  }
});
const input = $('#search-input');
input.addEventListener('input', () => { clearTimeout(sugTimer); const q = input.value.trim(); if (q.length < 2) return hideSuggest(); sugTimer = setTimeout(() => showSuggest(q), 150); });
input.addEventListener('keydown', e => {
  const items = $$('#suggest li'); if (!items.length || $('#suggest').hidden) return;
  if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
    e.preventDefault(); sugIdx = (sugIdx + (e.key === 'ArrowDown' ? 1 : -1) + items.length) % items.length;
    items.forEach((li, i) => li.setAttribute('aria-selected', i === sugIdx));
    input.value = items[sugIdx].dataset.q;
  }
});
$('#search-form').addEventListener('submit', e => { e.preventDefault(); goSearch(input.value); });
$('#offline-retry').onclick = () => route();
window.addEventListener('online', () => route());
window.addEventListener('hashchange', route);

/* ---------- boot ---------- */
loadCats();
loadCart().catch(() => {});
route();
})();
