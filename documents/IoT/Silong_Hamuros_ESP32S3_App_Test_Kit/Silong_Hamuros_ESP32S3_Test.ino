/*
  Silong Hamuros | ESP32-S3 Bench Test | Rev A (2026-11)
  AHT30 (direct I2C with CRC8), rain sensor, and TB6612FNG channel A.
  Motor is SERIAL JOG ONLY by default: f/r = max 350 ms, s = stop.
  No automatic cover movement; no position sensing or limit switches.

  To connect to the companion local test backend, edit WIFI_SSID,
  WIFI_PASSWORD, SERVER_BASE and DEVICE_TOKEN below.
  Never commit real passwords/tokens to a public repository.
  Serial Monitor: 115200 baud.
*/
#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>

// ---------- USER SETTINGS ----------
const char* WIFI_SSID      = "YOUR_WIFI_NAME";
const char* WIFI_PASSWORD  = "YOUR_WIFI_PASSWORD";
const char* SERVER_BASE    = ""; // Set to http://YOUR_COMPUTER_LAN_IP:8787
const char* DEVICE_TOKEN   = "CHANGE_ME_DEVICE_TOKEN";
// For HTTPS, provide the issuing CA certificate in PEM format.
// No insecure (setInsecure) TLS mode is used in this sketch.
const char* ROOT_CA_PEM    = "";

// Confirm these GPIOs are free on YOUR specific ESP32-S3 board.
constexpr int PIN_AHT_SDA   = 8;
constexpr int PIN_AHT_SCL   = 9;
constexpr int PIN_RAIN_AO   = 4;
constexpr int PIN_RAIN_DO   = 5;
constexpr int PIN_MOTOR_IN1 = 10;
constexpr int PIN_MOTOR_IN2 = 11;
constexpr int PIN_MOTOR_PWM = 12;
constexpr int PIN_MOTOR_STBY= 13;

// Many FC-37/YL-83 modules set DO LOW when wet. Verify yours.
constexpr bool RAIN_WET_WHEN_DO_LOW = true;
constexpr unsigned long MOTOR_JOG_MS = 350; // keep motor DETACHED from roller for first tests
constexpr unsigned long SENSOR_INTERVAL_MS = 2500;
constexpr unsigned long UPLOAD_INTERVAL_MS = 5000;
constexpr unsigned long COMMAND_POLL_MS = 1500;
// Only set TRUE for a free-spinning, detached motor after manual tests pass.
constexpr bool ALLOW_REMOTE_BENCH_JOG = false;

constexpr uint8_t AHT_ADDR = 0x38;
float temperatureC = NAN, humidityPct = NAN;
int rainRaw = -1;
bool ahtValid = false, rainValid = false, rainWet = false;
unsigned long lastSensor = 0, lastUpload = 0, lastPoll = 0;
bool motorRunning = false;
unsigned long motorStopAt = 0;
String lastCommandId;

uint8_t crc8AHT(const uint8_t *b, size_t n) {
  uint8_t crc=0xFF;
  for (size_t i=0;i<n;i++) {
    crc^=b[i];
    for (int k=0;k<8;k++) crc=(crc & 0x80) ? (uint8_t)((crc<<1)^0x31) : (uint8_t)(crc<<1);
  }
  return crc;
}

bool ahtRead(float &t, float &h) {
  // Standard AHT30 measurement command; read 6 data bytes + CRC.
  Wire.beginTransmission(AHT_ADDR);
  Wire.write(0xAC); Wire.write(0x33); Wire.write(0x00);
  if (Wire.endTransmission() != 0) return false;
  delay(90);
  uint8_t data[7];
  int n=Wire.requestFrom((uint8_t)AHT_ADDR,(uint8_t)7);
  if (n!=7) { while(Wire.available()) Wire.read(); return false; }
  for(int i=0;i<7;i++) data[i]=Wire.read();
  if ((data[0] & 0x80) || crc8AHT(data,6)!=data[6]) return false;
  uint32_t rawH=((uint32_t)data[1]<<12)|((uint32_t)data[2]<<4)|(data[3]>>4);
  uint32_t rawT=((uint32_t)(data[3]&15)<<16)|((uint32_t)data[4]<<8)|data[5];
  h = rawH * 100.0f / 1048576.0f;
  t = rawT * 200.0f / 1048576.0f - 50.0f;
  return isfinite(t)&&isfinite(h)&&t > -40&&t < 100&&h >= 0&&h <= 100;
}

void motorStop() {
  digitalWrite(PIN_MOTOR_PWM, LOW);
  digitalWrite(PIN_MOTOR_IN1, LOW);
  digitalWrite(PIN_MOTOR_IN2, LOW);
  digitalWrite(PIN_MOTOR_STBY, LOW);
  motorRunning = false;
}

bool motorJog(bool forward) {
  // Until the module and rain polarity are verified, fail safe.
  if (!rainValid || rainWet || motorRunning) {
    Serial.println("Motor jog refused: rain status unknown/wet, or motor already running.");
    return false;
  }
  motorStop();
  digitalWrite(PIN_MOTOR_IN1, forward ? HIGH : LOW);
  digitalWrite(PIN_MOTOR_IN2, forward ? LOW : HIGH);
  digitalWrite(PIN_MOTOR_PWM, HIGH); // full-power brief jog; not PWM speed control
  digitalWrite(PIN_MOTOR_STBY, HIGH);
  motorRunning = true;
  motorStopAt = millis() + MOTOR_JOG_MS;
  Serial.printf("BENCH JOG: %s for %lu ms (no cover attached)\n",forward?"forward":"reverse",MOTOR_JOG_MS);
  return true;
}

void sampleSensors() {
  rainRaw = analogRead(PIN_RAIN_AO);
  const int rainD = digitalRead(PIN_RAIN_DO);
  rainValid = (rainD == LOW || rainD == HIGH);
  rainWet = rainValid && (RAIN_WET_WHEN_DO_LOW ? rainD == LOW : rainD == HIGH);
  float t,h;
  ahtValid = ahtRead(t,h);
  if (ahtValid) { temperatureC=t; humidityPct=h; }
  else { temperatureC=NAN; humidityPct=NAN; }
  Serial.printf("RAIN: DO=%d AO=%d wet=%s | AHT30: ",rainD,rainRaw,rainWet?"YES":"no");
  if (ahtValid) Serial.printf("%.2f C, %.2f %%RH\n",temperatureC,humidityPct);
  else Serial.println("READ FAILED (check I2C 0x38, wiring/CRC)");
}

String numericOrNull(float v) { return isfinite(v) ? String(v,2) : String("null"); }
String endpoint(const char* path) {
  String base(SERVER_BASE);
  while(base.endsWith("/"))base.remove(base.length()-1);
  return base + path;
}

bool isConfigured() {
  return String(WIFI_SSID)!="YOUR_WIFI_NAME" &&
         strlen(SERVER_BASE) > 0 &&
         String(DEVICE_TOKEN)!="CHANGE_ME_DEVICE_TOKEN";
}

int httpRequest(const char* method, const String &path, const String &body, String &response) {
  if (WiFi.status()!=WL_CONNECTED || !isConfigured()) return -1;
  const String url=endpoint(path.c_str());
  HTTPClient http;
  http.setConnectTimeout(3500);
  http.setTimeout(4000);
  WiFiClient basic;
  WiFiClientSecure tls;
  if(url.startsWith("https://")) {
    if(strlen(ROOT_CA_PEM)==0) { Serial.println("HTTPS needs ROOT_CA_PEM; no insecure TLS fallback."); return -2; }
    tls.setCACert(ROOT_CA_PEM);
    if(!http.begin(tls,url))return -2;
  } else if(url.startsWith("http://")) {
    if(!http.begin(basic,url))return -2;
  } else return -2;
  http.addHeader("Authorization",String("Bearer ")+DEVICE_TOKEN);
  if(strlen(method)==0 || strcmp(method,"POST")==0) http.addHeader("Content-Type","application/json");
  int code = strcmp(method,"GET")==0 ? http.GET() : http.POST(body);
  if(code>0) response=http.getString();
  else response="";
  http.end();
  return code;
}

void uploadTelemetry() {
  if(!isConfigured()) return;
  String j="{";
  j += "\"temperatureC\":" + numericOrNull(temperatureC);
  j += ",\"humidityPct\":" + numericOrNull(humidityPct);
  j += ",\"wet\":" + String(rainValid ? (rainWet?"true":"false") : "null");
  j += ",\"rainRaw\":" + String(rainRaw >= 0 ? String(rainRaw) : "null");
  j += ",\"cover\":\"unknown\""; // no position sensors = cannot know cover position
  j += ",\"paused\":false";
  j += ",\"fault\":\""; // bench mode: disable dangerous full cover controls in app
  j += (ALLOW_REMOTE_BENCH_JOG ? "\"" : "bench_motor_only\"");
  j += "}";
  String result;
  int code=httpRequest("POST","/v1/device/telemetry",j,result);
  Serial.printf("SERVER POST telemetry -> HTTP %d %s\n",code,result.c_str());
}

// Optional remote app jogs: require both firmware toggle and backend opt-in.
// Commands are always short pulses, NOT a full open/close cycle.
void reportResult(const String& id, const char* status) {
  // IDs are generated by the trusted test backend as short hex strings.
  String data="{\"id\":\""+id+"\",\"status\":\""+String(status)+"\"}";
  String response; int code=httpRequest("POST","/v1/device/command-result",data,response);
  Serial.printf("COMMAND ACK -> %d\n",code);
}

void pollRemoteCommand() {
  if(!ALLOW_REMOTE_BENCH_JOG || !isConfigured())return;
  String response;
  int code=httpRequest("GET","/v1/device/command","",response);
  if(code!=200 || response.indexOf("\"command\":null") >=0)return;
  // Minimal JSON field extractor for known backend JSON; no external dependency.
  auto valueOf=[&response](const char* key)->String {
    String k=String("\"")+key+"\":\""; int i=response.indexOf(k);
    if(i<0)return ""; i+=k.length(); int end=response.indexOf('"',i);
    return end>=i ? response.substring(i,end):"";
  };
  String id=valueOf("id"), action=valueOf("action");
  if(id.length()==0||id.length()>64||action.length()==0||id==lastCommandId)return;
  lastCommandId=id;
  if(action=="stop") {motorStop();reportResult(id,"completed");}
  else if(action=="open" || action=="close") {
    bool ok=motorJog(action=="open");
    reportResult(id,ok?"completed":"rejected");
  } else reportResult(id,"rejected");
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("Silong Hamuros ESP32-S3 bench test (NOT full automated cover)");
  // Configure outputs to safely LOW before connecting motor supply.
  pinMode(PIN_MOTOR_PWM,OUTPUT); pinMode(PIN_MOTOR_IN1,OUTPUT);
  pinMode(PIN_MOTOR_IN2,OUTPUT); pinMode(PIN_MOTOR_STBY,OUTPUT);
  motorStop();
  pinMode(PIN_RAIN_DO,INPUT);
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_RAIN_AO,ADC_11db);
  Wire.begin(PIN_AHT_SDA,PIN_AHT_SCL);
  Wire.setClock(100000);
  delay(100);
  Wire.beginTransmission(AHT_ADDR);
  Serial.printf("AHT30 I2C 0x38: %s\n", Wire.endTransmission()==0?"detected":"NOT FOUND");
  if(isConfigured()) {
    WiFi.mode(WIFI_STA); WiFi.begin(WIFI_SSID,WIFI_PASSWORD);
    Serial.print("WiFi connecting");
    unsigned long start=millis();
    while(WiFi.status()!=WL_CONNECTED && millis()-start<10000) {delay(250);Serial.print(".");}
    Serial.println(WiFi.status()==WL_CONNECTED?" connected":" unavailable (serial test still works)");
    if(WiFi.status()==WL_CONNECTED) Serial.println(WiFi.localIP());
  } else Serial.println("Network not configured; SERIAL-ONLY test. Edit settings for app telemetry.");
  sampleSensors();
  lastSensor=millis();
  Serial.println("Serial commands: f = forward 350ms, r = reverse 350ms, s = stop. MOTOR DETACHED FROM COVER!");
}

void loop() {
  while(Serial.available()) {
    const char c=Serial.read();
    if(c=='s'||c=='S')motorStop();
    if(c=='f'||c=='F')motorJog(true);
    if(c=='r'||c=='R')motorJog(false);
  }
  // unsigned subtraction handles millis() rollover.
  if(motorRunning && (int32_t)(millis()-motorStopAt)>=0)motorStop();
  if(millis()-lastSensor>=SENSOR_INTERVAL_MS) {lastSensor=millis();sampleSensors();}
  if(millis()-lastUpload>=UPLOAD_INTERVAL_MS) {lastUpload=millis();uploadTelemetry();}
  if(millis()-lastPoll>=COMMAND_POLL_MS) {lastPoll=millis();pollRemoteCommand();}
  if(isConfigured() && WiFi.status()!=WL_CONNECTED) {
    static unsigned long lastReconnect=0;
    if(millis()-lastReconnect>15000) {lastReconnect=millis();WiFi.reconnect();}
  }
  delay(5);
}
