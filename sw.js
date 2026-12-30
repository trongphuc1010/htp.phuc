// Trọng Phúc Smart – service worker: mở app và nút một chạm NGAY từ bản lưu trong máy, không chờ mạng.
// Bản mới trên GitHub được tải phía sau, dùng cho lần mở kế tiếp (app hiện thông báo khi có).
const CACHE = 'htp-phuc-v25';
const FILES = ['./index.html', './manifest.webmanifest', './mqtt.min.js', './icon-192.png', './icon-512.png', './logo.svg', './jszip.min.js', './nut.html', './sc-maylanh.png', './sc-remote.png'];
const URLS = FILES.map(f => new URL(f, self.location).href), HOME = URLS[0], ROOT = new URL('./', self.location).href;
const tell = async () => (await self.clients.matchAll({ type: 'window' })).forEach(c => c.postMessage('moi'));

self.addEventListener('install', e => {
  e.waitUntil(caches.open(CACHE).then(c => c.addAll(URLS.map(u => new Request(u, { cache: 'reload' })))).then(() => self.skipWaiting()));
});
self.addEventListener('activate', e => {
  e.waitUntil((async () => {
    const old = (await caches.keys()).filter(k => k !== CACHE);
    await Promise.all(old.map(k => caches.delete(k)));
    await self.clients.claim();
    if (old.length) await tell();
  })());
});

// Hỏi GitHub xem file có bản mới không. Chờ 3 giây để nhường đường truyền cho lệnh bật/tắt.
const last = {};
async function refresh(u) {
  if (Date.now() - (last[u] || 0) < 60000) return;
  last[u] = Date.now();
  await new Promise(r => setTimeout(r, 3000));
  try {
    const r = await fetch(u, { cache: 'no-cache' });
    if (!r.ok) return;
    const c = await caches.open(CACHE), old = await c.match(u), copy = r.clone();
    const changed = u === HOME && old && (await old.text()) !== (await r.text());
    await c.put(u, copy);
    if (changed) await tell();
  } catch (e) { last[u] = 0; }
}
self.addEventListener('fetch', e => {
  if (e.request.method !== 'GET') return;
  const u = e.request.url.split(/[?#]/)[0], key = u === ROOT ? HOME : u;
  if (URLS.includes(key)) {
    e.waitUntil(refresh(key));
    e.respondWith(caches.open(CACHE).then(c => c.match(key)).then(r => r || fetch(key)));
  } else if (u.startsWith(ROOT + 'firmware/')) {   // code mạch cho trang "Tạo code nạp": luôn lấy bản mới, mất mạng mới dùng bản lưu
    e.respondWith(fetch(e.request, { cache: 'no-cache' }).then(r => {
      if (r.ok) { const copy = r.clone(); e.waitUntil(caches.open(CACHE).then(c => c.put(u, copy))); }
      return r;
    }).catch(() => caches.match(u).then(r => r || Response.error())));
  }
});
