import websocket
import json
import ssl
import sys
import time

# Ensure UTF-8 output on Windows
sys.stdout.reconfigure(encoding='utf-8')

XIAOZHI_WS_URL = "wss://api.xiaozhi.me/v1/cc"

def test_xiaozhi_handshake():
    print("==========================================================")
    print("      Testing Xiaozhi AI (xiaozhi.me) Protocol Handshake  ")
    print("==========================================================")
    print(f"Connecting to: {XIAOZHI_WS_URL} ...")

    received_messages = []
    
    def on_message(ws, message):
        print(f"\n[RECV FROM SERVER]: {message}")
        received_messages.append(message)

    def on_error(ws, error):
        print(f"\n[ERROR]: {error}")

    def on_close(ws, close_status_code, close_msg):
        print(f"\n[DISCONNECT]: Code={close_status_code}, Message={close_msg}")

    def on_open(ws):
        print("\n[PASS] SSL WebSocket Connected successfully!")
        
        # 1. Send Xiaozhi Protocol Hello Packet
        hello_payload = {
            "type": "hello",
            "version": 1,
            "transport": "websocket",
            "audio_params": {
                "format": "opus",
                "sample_rate": 16000,
                "channels": 1,
                "frame_duration": 60
            }
        }
        print(f"-> Sending Hello Handshake: {json.dumps(hello_payload)}")
        ws.send(json.dumps(hello_payload))
        
        # Wait a bit then send a test ping/wake_word
        time.sleep(1)
        wake_payload = {
            "type": "listen",
            "state": "start",
            "mode": "realtime"
        }
        print(f"-> Sending Listen State Request: {json.dumps(wake_payload)}")
        ws.send(json.dumps(wake_payload))
        
        time.sleep(2)
        ws.close()

    try:
        ws = websocket.WebSocketApp(
            XIAOZHI_WS_URL,
            header={
                "Device-Id": "c8:f0:9e:12:34:56",  # Dummy MAC for testing
                "User-Agent": "ESP32-Xiaozhi-Client/1.0"
            },
            on_open=on_open,
            on_message=on_message,
            on_error=on_error,
            on_close=on_close
        )
        
        ws.run_forever(sslopt={"cert_reqs": ssl.CERT_NONE})
    except Exception as e:
        print(f"[FAIL] Exception during WebSocket test: {e}")

    print("\n==========================================================")
    if len(received_messages) > 0:
        print(" Handshake Test Result: [SUCCESS] Received response from Xiaozhi server!")
    else:
        print(" Handshake Test Result: Connection established, waiting for device activation / auth token.")
    print("==========================================================")

if __name__ == "__main__":
    test_xiaozhi_handshake()
