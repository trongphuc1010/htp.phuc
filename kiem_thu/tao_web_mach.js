// Tạo lại firmware/web_index.h từ index.html (web mở được khi điện thoại ở cùng WiFi với mạch):  node kiem_thu/tao_web_mach.js
const fs = require('fs'), path = require('path'), zlib = require('zlib'), root = path.join(__dirname, '..');
const src = fs.readFileSync(path.join(root, 'index.html')), gz = zlib.gzipSync(src, { level: 9 }), out = path.join(root, 'firmware/web_index.h');
const rows = []; for (let i = 0; i < gz.length; i += 20) rows.push('  ' + [...gz.subarray(i, i + 20)].map(b => '0x' + b.toString(16).padStart(2, '0')).join(',') + ',');
fs.writeFileSync(out, `// TỰ ĐỘNG TẠO từ index.html bằng kiem_thu/tao_web_mach.js – đừng sửa tay file này
// Giao diện gốc ${src.length} byte, nén gzip còn ${gz.length} byte
#pragma once
#include <Arduino.h>
const uint8_t INDEX_HTML_GZ[] PROGMEM = {
${rows.join('\n').replace(/,$/, '')}
};
const size_t INDEX_HTML_GZ_LEN = ${gz.length};
`);
console.log(`index.html ${src.length} byte → ${gz.length} byte trong mạch`);
