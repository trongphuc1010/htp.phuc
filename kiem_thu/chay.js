// Kiểm tra nhanh trước khi đưa lên GitHub:  node kiem_thu/chay.js
// 1) câu nói → app hiểu đúng việc   2) các file đi kèm khớp nhau (bản nhúng trong mạch, số phiên bản)
const fs = require('fs'), path = require('path'), zlib = require('zlib');
const root = path.join(__dirname, '..'), read = f => fs.readFileSync(path.join(root, f), 'utf8');
const html = read(process.argv[2] || 'index.html'); let bad = 0, n = 0;
const ok = (c, m) => { n++; if (!c) { bad++; console.log('HỎNG  ' + m); } };
// Phần hiểu câu nói là chữ thuần, nằm giữa hai mốc này trong index.html
const a = html.indexOf('const vnorm = '), b = html.indexOf('/* ---------- hết HẸN GIỜ');
const { HEN, acVoiceParse } = new Function(html.slice(a, b) + ';return { HEN, acVoiceParse };')();
const P = [['Đèn phòng khách', 'đèn phòng khách, phòng khách'], ['Đèn phòng ngủ', 'đèn phòng ngủ, phòng ngủ'], ['Sân vườn', 'đèn sân'], ['Quạt trần', 'quạt trần, quạt'], ['Quạt bếp', ''], ['Máy lạnh', 'máy lạnh, điều hòa, điều hoà', 1], ['Ổ cắm tủ lạnh', ''], ['Máy bơm', 'máy bơm, bơm nước']].map(([n, v, ac], i) => ({ g: ac ? 60 : i, n, v, h: 0, ac }));
P.push({ g: 99, n: 'Đèn ẩn', v: '', h: 1 });
const items = P.filter(p => !p.h).map(p => ({ k: 'k', p })), NOW = new Date(2026, 11, 30, 12);
const plain = t => HEN.plain(t, P).map(x => x.v + (x.all ? '*' : '') + '[' + x.idx + ']' + (x.hold ? 'h' : '')).join(' ');
const sw = t => {   // bật/tắt và hẹn giờ
  const h = HEN.parse(t, P, NOW); if (!h) return plain(t);
  return h.kind + ':' + (h.list ? h.list.map(x => `${x.v}@${x.hh}:${x.mm}`).join(' ') : h.v != null ? h.v : '') + '[' + (h.kind === 'err' ? '' : h.idx) + ']';
};
const ac = t => {   // máy lạnh
  const c = acVoiceParse(t, items); if (!c) return '-'; if (c.later) return 'later';
  return [c.p != null && 'p' + c.p, c.t != null && 't' + c.t, c.d && 'd' + c.d, c.mode && 'm' + c.mode, c.fan && 'f' + c.fan, c.sw != null && 'sw' + c.sw].filter(Boolean).join(' ') + (c.rest && plain(c.rest) ? ' + ' + plain(c.rest) : '');
};
const G = { D: '0,1,2', Q: '3,4', ALL: '0,1,2,3,4,5,6,7' };
for (const [f, run] of [['cau_bat_tat.json', sw], ['cau_may_lanh.json', ac]]) for (const [t, want] of JSON.parse(read('kiem_thu/' + f))) {
  const w = want.replace(/\[(D|Q|ALL)\]/g, (_, x) => '[' + G[x] + ']'), g = run(t); ok(g === w, `“${t}” | cần ${w || '(không làm gì)'} | ra ${g || '(không làm gì)'}`);
}
const wh = read('firmware/web_index.h'), gz = Buffer.from(wh.match(/0x[0-9a-f]{2}/g).map(x => parseInt(x, 16)));
ok(zlib.gunzipSync(gz).toString() === read('index.html'), 'firmware/web_index.h chưa tạo lại theo index.html');
ok(+(wh.match(/GZ_LEN = (\d+)/) || [])[1] === gz.length, 'firmware/web_index.h ghi sai độ dài');
const ver = (html.match(/APP_VER = '([^']+)'/) || [])[1];
ok(read('README.md').includes('App ' + ver + ' '), `README.md chưa ghi App ${ver}`);
const fw = (read('firmware/htp_phuc.ino').match(/#define\s+FW_VERSION\s+"([^"]+)"/) || [])[1]; ok(read('README.md').includes('Firmware ' + fw), `README.md chưa ghi Firmware ${fw}`);
for (const f of read('sw.js').match(/'\.\/[^']+'/g).map(x => x.slice(3, -1)).filter(Boolean)) ok(fs.existsSync(path.join(root, f)), 'sw.js nhắc tới file không có: ' + f);
console.log(`${n - bad}/${n} mục đạt`); process.exitCode = bad ? 1 : 0;
