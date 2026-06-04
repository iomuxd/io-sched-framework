/* Temporary diagnostic: print D3 (button) state changes. */
void setup() {
    Serial.begin(115200);
    pinMode(3, INPUT_PULLUP);
    delay(200);
    Serial.print("BOOT D3=");
    Serial.println(digitalRead(3));
}

void loop() {
    static int prev = -1;
    int v = digitalRead(3);
    if (v != prev) {
        Serial.print("D3=");
        Serial.print(v);
        Serial.println(v == LOW ? "  <== PRESSED" : "  (released)");
        prev = v;
    }
    delay(15);
}
