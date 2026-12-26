import urllib.request
import urllib.parse
import re
import time
import ssl
import sys

# Set stdout to UTF-8 to prevent Windows cp1252 UnicodeEncodeError
sys.stdout.reconfigure(encoding='utf-8')

# Create unverified SSL context in case of certificate chain issues
ssl_ctx = ssl.create_default_context()
ssl_ctx.check_hostname = False
ssl_ctx.verify_mode = ssl.CERT_NONE

HEADERS = {
    'User-Agent': 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) ESP32-Stream-Tester/1.0'
}

def test_rss_podcast(name, rss_url):
    print(f"\n==========================================")
    print(f"Testing RSS Podcast Feed: [{name}]")
    print(f"RSS URL: {rss_url}")
    start_time = time.time()
    try:
        req = urllib.request.Request(rss_url, headers=HEADERS)
        with urllib.request.urlopen(req, context=ssl_ctx, timeout=10) as response:
            status = response.status
            content_type = response.headers.get('Content-Type', 'unknown')
            data = response.read().decode('utf-8', errors='ignore')
            duration = (time.time() - start_time) * 1000
            print(f" -> RSS HTTP Status: {status} ({duration:.1f}ms)")
            print(f" -> RSS Content-Type: {content_type}")

            # Extract title using regex
            title_match = re.search(r'<item>.*?<title>(.*?)</title>', data, re.DOTALL)
            title = title_match.group(1).strip() if title_match else "No Title Found"
            # Remove CDATA wrapper if present
            title = re.sub(r'<!\[CDATA\[(.*?)\]\]>', r'\1', title)
            print(f" -> Latest Episode Title: {title}")

            # Extract enclosure URL using regex (resilient against CDATA XML issues)
            enclosure_match = re.search(r'<enclosure[^>]+url=["\']([^"\']+)["\']', data, re.IGNORECASE)
            if enclosure_match:
                audio_url = enclosure_match.group(1)
                print(f" -> Audio Stream URL: {audio_url}")
                return test_audio_chunk(audio_url)
            else:
                print(" -> [FAIL] No <enclosure> audio URL found in RSS.")
                return False

    except Exception as e:
        print(f" -> [ERROR] Failed to test RSS feed: {e}")
        return False

def test_audio_chunk(audio_url, name=None):
    if name:
        print(f"\n------------------------------------------")
        print(f"Testing Direct Stream: [{name}]")
        print(f"URL: {audio_url}")
    start_time = time.time()
    try:
        req = urllib.request.Request(audio_url, headers=HEADERS)
        with urllib.request.urlopen(req, context=ssl_ctx, timeout=10) as response:
            status = response.status
            content_type = response.headers.get('Content-Type', 'unknown')
            content_length = response.headers.get('Content-Length', 'Live Stream (Unknown Length)')
            
            # Try reading 32KB chunk (simulating ESP32 buffer fetch)
            chunk = response.read(32768)
            duration = (time.time() - start_time) * 1000

            print(f" -> Stream Status: {status} ({duration:.1f}ms latency)")
            print(f" -> Content-Type: {content_type}")
            print(f" -> Content-Length: {content_length}")
            print(f" -> Received initial chunk: {len(chunk)} bytes")
            if len(chunk) > 0:
                print(" -> [PASS] Stream is valid & active!")
                return True
            else:
                print(" -> [FAIL] Stream returned 0 bytes.")
                return False
    except Exception as e:
        print(f" -> [ERROR] Stream failed: {e}")
        return False

def main():
    print("Starting Audio Stream & News Resource Testing Script...")

    results = {}

    # 1. Test RSS Podcasts & News Flash Feeds
    rss_feeds = [
        ("BBC Global News Podcast", "https://podcasts.files.bbci.co.uk/p02nq0gn.rss"),
        ("NPR News Now (Hourly)", "https://feeds.npr.org/500005/podcast.xml"),
        ("NHK World English News", "https://www.nhk.or.jp/rj/podcast/rss/english.xml"),
        ("BBC 6 Minute English", "http://feeds.bbci.co.uk/learningenglish/english/features/6-minute-english/rss")
    ]

    for name, url in rss_feeds:
        results[name] = test_rss_podcast(name, url)

    # 2. Test Live Internet Radio Streams (MP3/AAC)
    live_streams = [
        ("BBC World Service Live Stream (Direct MP3)", "http://stream.live.vc.bbcmedia.co.uk/bbc_world_service"),
        ("Radio Paradise Main (MP3 128k)", "http://stream.radioparadise.com/mp3-128"),
        ("Radio Paradise Mellow (MP3 128k)", "http://stream.radioparadise.com/mellow-128"),
        ("FIP Radio France (MP3 Stream)", "http://icecast.radiofrance.fr/fip-midfi.mp3")
    ]

    for name, url in live_streams:
        results[name] = test_audio_chunk(url, name)

    print("\n==========================================")
    print("            SUMMARY REPORT                ")
    print("==========================================")
    for res_name, status in results.items():
        symbol = "[PASS] ✅" if status else "[FAIL] ❌"
        print(f"{symbol}  : {res_name}")

if __name__ == "__main__":
    main()
