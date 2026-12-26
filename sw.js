// htp.phuc – service worker: lưu app vào máy để mở nhanh, vẫn ưu tiên bản mới từ mạng
const CACHE = 'htp-phuc-v17';
const FILES = ['./', './index.html', './manifest.webmanifest', './mqtt.min.js', './icon-192.png', './icon-512.png', './logo.svg', './jszip.min.js', './nut.html', './sc-maylanh.png', './sc-remote.png'];
self.addEventListener('install', e => {
  e.waitUntil(caches.open(CACHE).then(c => c.addAll(FILES)).then(() => self.skipWaiting()));
});
self.addEventListener('activate', e => {
  e.waitUntil(caches.keys().then(ks => Promise.all(ks.filter(k => k !== CACHE).map(k => caches.delete(k)))).then(() => self.clients.claim()));
});
self.addEventListener('fetch', e => {
  if (e.request.method !== 'GET') return;
  const u = new URL(e.request.url);
  if (u.origin !== location.origin) return;
  e.respondWith(
    fetch(e.request, { cache: 'no-cache' }).then(r => {   // luôn hỏi GitHub bản mới, không dùng bản tạm 10 phút
      const copy = r.clone();
      caches.open(CACHE).then(c => c.put(e.request, copy));
      return r;
    }).catch(() => caches.match(e.request).then(r => r || caches.match('./index.html')))
  );
});
