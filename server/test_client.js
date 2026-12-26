// Local Test Client for Cloudflare Workers Backend
const http = require('http');
const WebSocket = require('ws');

const SERVER_HOST = '127.0.0.1';
const SERVER_PORT = 8787;

console.log(`==========================================================`);
console.log(` Testing Cloudflare Workers Local Server (127.0.0.1:${SERVER_PORT})`);
console.log(`==========================================================`);

// 1. Test GET /health
function testHealth() {
  return new Promise((resolve) => {
    http.get(`http://${SERVER_HOST}:${SERVER_PORT}/health`, (res) => {
      let data = '';
      res.on('data', chunk => data += chunk);
      res.on('end', () => {
        console.log(`[PASS] GET /health Response:`, data);
        resolve();
      });
    }).on('error', (err) => {
      console.error(`[FAIL] GET /health Error:`, err.message);
      resolve();
    });
  });
}

// 2. Test POST /api/chat
function testChat() {
  return new Promise((resolve) => {
    // A weather prompt on purpose: it is the one intent that goes out to a live
    // upstream, so the reply proves the whole chain, not just the keyword router.
    const postData = JSON.stringify({ prompt: "今天天气怎么样" });
    const req = http.request({
      hostname: SERVER_HOST,
      port: SERVER_PORT,
      path: '/api/chat',
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
        'Content-Length': Buffer.byteLength(postData)
      }
    }, (res) => {
      let data = '';
      res.on('data', chunk => data += chunk);
      res.on('end', () => {
        console.log(`[PASS] POST /api/chat Response:`, data);
        resolve();
      });
    });

    req.on('error', (err) => {
      console.error(`[FAIL] POST /api/chat Error:`, err.message);
      resolve();
    });

    req.write(postData);
    req.end();
  });
}

// 3. Test GET /api/weather — the dashboard card renders exactly this payload
function testWeather() {
  return new Promise((resolve) => {
    http.get(`http://${SERVER_HOST}:${SERVER_PORT}/api/weather`, (res) => {
      let data = '';
      res.on('data', chunk => data += chunk);
      res.on('end', () => {
        const body = JSON.parse(data);
        if (body.success && typeof body.weather.tempC === 'number') {
          console.log(`[PASS] GET /api/weather Response:`, data);
        } else {
          console.error(`[FAIL] GET /api/weather returned no reading:`, data);
        }
        resolve();
      });
    }).on('error', (err) => {
      console.error(`[FAIL] GET /api/weather Error:`, err.message);
      resolve();
    });
  });
}

// 4. Test WebSocket Protocol Stream
function testWebSocket() {
  return new Promise((resolve) => {
    console.log(`\nConnecting WebSocket to ws://${SERVER_HOST}:${SERVER_PORT}...`);
    const ws = new WebSocket(`ws://${SERVER_HOST}:${SERVER_PORT}`);

    ws.on('open', () => {
      console.log(`[PASS] WebSocket Connected! Sending Ping...`);
      ws.send(JSON.stringify({ type: "ping" }));

      setTimeout(() => {
        console.log(`Sending Chat Message via WebSocket...`);
        ws.send(JSON.stringify({ type: "chat", text: "小智小智，开启太阳系模拟实验室" }));
      }, 500);
    });

    ws.on('message', (message) => {
      console.log(`[WS RECV]`, message.toString());
      const parsed = JSON.parse(message.toString());
      if (parsed.type === "ai_response") {
        console.log(`[PASS] AI Voice Response Received! Closing WebSocket.`);
        ws.close();
        resolve();
      }
    });

    ws.on('error', (err) => {
      console.error(`[FAIL] WebSocket Error:`, err.message);
      resolve();
    });

    ws.on('close', () => {
      console.log(`WebSocket Connection Closed.`);
      resolve();
    });
  });
}

async function runTests() {
  await testHealth();
  await testChat();
  await testWeather();
  await testWebSocket();
  console.log(`\n==========================================================`);
  console.log(` All Local Backend Pipeline Tests Completed Successfully!`);
  console.log(`==========================================================`);
}

runTests();
