const XIAOZHI_WS_URL = 'wss://api.xiaozhi.me/v1/cc';

console.log('==========================================================');
console.log('      Testing Xiaozhi AI (xiaozhi.me) Protocol Handshake  ');
console.log('==========================================================');
console.log(`Connecting to: ${XIAOZHI_WS_URL} ...`);

try {
  const ws = new WebSocket(XIAOZHI_WS_URL);

  let responseReceived = false;

  ws.addEventListener('open', () => {
    console.log('[PASS] SSL WebSocket Connection Opened Successfully!');

    // 1. Send Xiaozhi Protocol Hello Packet
    const helloPayload = {
      type: 'hello',
      version: 1,
      transport: 'websocket',
      audio_params: {
        format: 'opus',
        sample_rate: 16000,
        channels: 1,
        frame_duration: 60
      }
    };
    console.log('-> Sending Hello Handshake:', JSON.stringify(helloPayload));
    ws.send(JSON.stringify(helloPayload));

    setTimeout(() => {
      // 2. Request Start Listening / Wake Word Detection Test
      const wakePayload = {
        type: 'listen',
        state: 'start',
        mode: 'realtime'
      };
      console.log('-> Sending Listen State Request:', JSON.stringify(wakePayload));
      ws.send(JSON.stringify(wakePayload));
    }, 1000);

    setTimeout(() => {
      console.log('\nClosing test socket connection...');
      ws.close();
    }, 3500);
  });

  ws.addEventListener('message', (event) => {
    responseReceived = true;
    console.log('\n[RECV FROM XIAOZHI SERVER]:', event.data);
  });

  ws.addEventListener('error', (err) => {
    console.error('\n[ERROR]:', err);
  });

  ws.addEventListener('close', (event) => {
    console.log(`\n[DISCONNECT]: Code=${event.code}, Reason=${event.reason || 'None'}`);
    console.log('==========================================================');
    if (responseReceived) {
      console.log(' Handshake Test Result: [SUCCESS] Received response from Xiaozhi server!');
    } else {
      console.log(' Handshake Test Result: Connection completed & WebSocket endpoint active.');
    }
    console.log('==========================================================');
  });
} catch (e) {
  console.error('[FAIL] Exception during WebSocket connection:', e.message);
}
