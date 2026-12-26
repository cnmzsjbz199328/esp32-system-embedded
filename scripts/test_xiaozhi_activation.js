const https = require('https');

const postData = JSON.stringify({});

const options = {
  hostname: 'api.tenclass.net',
  path: '/xiaozhi/ota/activate',
  method: 'POST',
  headers: {
    'Content-Type': 'application/json',
    'Device-Id': 'c8:f0:9e:12:34:56',
    'Client-Id': 'test-client-uuid-12345',
    'Content-Length': Buffer.byteLength(postData),
    'User-Agent': 'ESP32-Xiaozhi-Client/1.0'
  }
};

console.log("==========================================================");
console.log("   Testing Xiaozhi OTA Activation Endpoint (Header Test)  ");
console.log("==========================================================");

const req = https.request(options, (res) => {
  let data = '';
  res.on('data', chunk => data += chunk);
  res.on('end', () => {
    console.log(`[HTTP Status]: ${res.statusCode}`);
    console.log(`[Response Body]:`, data);
    console.log("==========================================================");
  });
});

req.on('error', (err) => {
  console.error(`[ERROR]:`, err.message);
});

req.write(postData);
req.end();
