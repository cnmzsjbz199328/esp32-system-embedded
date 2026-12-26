const https = require('https');

const endpoints = [
  'https://api.xiaozhi.me/v1/ota',
  'https://api.xiaozhi.me/v1/',
  'https://xiaozhi.me/api/health',
  'https://xiaozhi.me/api/version'
];

endpoints.forEach((url) => {
  https.get(url, (res) => {
    let data = '';
    res.on('data', chunk => data += chunk);
    res.on('end', () => {
      console.log(`[HTTP GET ${res.statusCode}] ${url}`);
      console.log(` -> Body: ${data.substring(0, 150)}\n`);
    });
  }).on('error', (err) => {
    console.error(`[ERROR] ${url}: ${err.message}`);
  });
});
