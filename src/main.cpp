#include <iostream>

#if defined(TARGET_NATIVE)

int main(int argc, char** argv) {
    std::cout << "esp32-system-embedded Desktop Simulator initialized." << std::endl;
    return 0;
}

#else

#include <Arduino.h>

void setup() {
    Serial.begin(115200);
    Serial.println("esp32-system-embedded Firmware Initializing...");
}

void loop() {
    delay(1000);
}

#endif
