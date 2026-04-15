#include <WiFiS3.h>

// ─── Pin Definitions ───────────────────────────────────────────
#define IN1  5
#define IN2  6
#define IN3  9
#define IN4  10
#define ENA  3
#define ENB  11
#define TRIG 7
#define ECHO 8

// ─── WiFi Config ───────────────────────────────────────────────
char ssid[] = "ockattu";
char pass[] = "ockattu0506";
WiFiServer server(80);

// ─── Speed & Distance Config ───────────────────────────────────
int  speedValue     = 180;
int  baseSpeed      = 180;
const int MIN_SPEED = 60;
const int MAX_SPEED = 255;

// ─── Proportional Braking Zones ────────────────────────────────
const int DIST_FULL  = 60;
const int DIST_HALF  = 40;
const int DIST_CRAWL = 25;
int       safeDistance = 20;

// ─── Motor Balance ─────────────────────────────────────────────
const int LEFT_TRIM  = 180;
const int RIGHT_TRIM = 180;

// ─── Calibration ───────────────────────────────────────────────
const int TURN_90_MS  = 250;
const int TURN_180_MS = 500;
const int CIRCLE_MS   = 2000;
const int ACCEL_STEP  = 15;
const int ACCEL_DELAY = 20;

// ─── Watchdog ──────────────────────────────────────────────────
const unsigned long WATCHDOG_TIMEOUT = 30000;
unsigned long lastCommandTime = 0;

// ─── Stuck Detection ───────────────────────────────────────────
const unsigned long STUCK_CHECK_MS  = 2000;
const int           STUCK_DIST_DELTA = 5;
unsigned long lastStuckCheck = 0;
long          lastStuckDist  = 999;

// ─── State ─────────────────────────────────────────────────────
bool routineRunning  = false;
bool movingForward   = false;
bool patrolActive    = false;
bool wallFollowActive = false;

// ─── Return to Start Log ───────────────────────────────────────
struct Move { char cmd; unsigned long duration; };
const int MAX_MOVES = 50;
Move moveLog[MAX_MOVES];
int  moveCount = 0;
bool logging   = true;

// ─── Command Queue ─────────────────────────────────────────────
const int QUEUE_SIZE = 10;
String    cmdQueue[QUEUE_SIZE];
int       queueHead  = 0;
int       queueTail  = 0;
int       queueCount = 0;

// ─── Distance Cache ────────────────────────────────────────────
unsigned long lastDistanceRead = 0;
long cachedDistance = 999;

// ══════════════════════════════════════════════════════════════
// CONFIRMED WIRING:
//  IN1 HIGH, IN2 LOW  → Left  wheel FORWARD
//  IN1 LOW,  IN2 HIGH → Left  wheel BACKWARD
//  IN3 HIGH, IN4 LOW  → Right wheel FORWARD
//  IN3 LOW,  IN4 HIGH → Right wheel BACKWARD
// ══════════════════════════════════════════════════════════════

// ─── Ultrasonic ────────────────────────────────────────────────
long readDistance() {
  if (movingForward) {
    digitalWrite(TRIG, LOW);  delayMicroseconds(2);
    digitalWrite(TRIG, HIGH); delayMicroseconds(10);
    digitalWrite(TRIG, LOW);
    long duration = pulseIn(ECHO, HIGH, 30000);
    cachedDistance = (duration == 0) ? 999 : duration * 0.034 / 2;
    lastDistanceRead = millis();
    return cachedDistance;
  }
  unsigned long now = millis();
  if (now - lastDistanceRead >= 50) {
    digitalWrite(TRIG, LOW);  delayMicroseconds(2);
    digitalWrite(TRIG, HIGH); delayMicroseconds(10);
    digitalWrite(TRIG, LOW);
    long duration = pulseIn(ECHO, HIGH, 30000);
    cachedDistance = (duration == 0) ? 999 : duration * 0.034 / 2;
    lastDistanceRead = now;
  }
  return cachedDistance;
}

// ─── Proportional Speed ────────────────────────────────────────
int getProportionalSpeed() {
  long dist = readDistance();
  if (dist >= DIST_FULL)  return baseSpeed;
  if (dist >= DIST_HALF)  return baseSpeed / 2;
  if (dist >= DIST_CRAWL) return MIN_SPEED + 20;
  return 0;
}

// ─── Motor Helpers ─────────────────────────────────────────────
void setMotorSpeeds(int leftSpeed, int rightSpeed) {
  analogWrite(ENA, constrain(leftSpeed,  0, MAX_SPEED));
  analogWrite(ENB, constrain(rightSpeed, 0, MAX_SPEED));
}

void stopMotors() {
  setMotorSpeeds(0, 0);
  digitalWrite(IN1, LOW); digitalWrite(IN2, LOW);
  digitalWrite(IN3, LOW); digitalWrite(IN4, LOW);
  movingForward = false;
}

void smoothAccelTo(int targetSpeed) {
  for (int s = MIN_SPEED; s <= targetSpeed; s += ACCEL_STEP) {
    setMotorSpeeds(
      map(s, 0, MAX_SPEED, 0, LEFT_TRIM),
      map(s, 0, MAX_SPEED, 0, RIGHT_TRIM)
    );
    delay(ACCEL_DELAY);
  }
}

// ─── Move Logger ───────────────────────────────────────────────
void logMove(char cmd, unsigned long duration) {
  if (!logging || moveCount >= MAX_MOVES) return;
  moveLog[moveCount].cmd      = cmd;
  moveLog[moveCount].duration = duration;
  moveCount++;
}

// ─── Command Queue ─────────────────────────────────────────────
bool queuePush(String cmd) {
  if (queueCount >= QUEUE_SIZE) return false;
  cmdQueue[queueTail] = cmd;
  queueTail = (queueTail + 1) % QUEUE_SIZE;
  queueCount++;
  return true;
}

String queuePop() {
  if (queueCount == 0) return "";
  String cmd = cmdQueue[queueHead];
  queueHead = (queueHead + 1) % QUEUE_SIZE;
  queueCount--;
  return cmd;
}

// ─── Raw Movements ─────────────────────────────────────────────
void rawForward() {
  setMotorSpeeds(map(speedValue,0,MAX_SPEED,0,LEFT_TRIM), map(speedValue,0,MAX_SPEED,0,RIGHT_TRIM));
  digitalWrite(IN1, HIGH); digitalWrite(IN2, LOW);
  digitalWrite(IN3, HIGH); digitalWrite(IN4, LOW);
}

void rawBackward() {
  setMotorSpeeds(map(speedValue,0,MAX_SPEED,0,LEFT_TRIM), map(speedValue,0,MAX_SPEED,0,RIGHT_TRIM));
  digitalWrite(IN1, LOW);  digitalWrite(IN2, HIGH);
  digitalWrite(IN3, LOW);  digitalWrite(IN4, HIGH);
}

void rawLeft() {
  setMotorSpeeds(map(speedValue,0,MAX_SPEED,0,LEFT_TRIM), map(speedValue,0,MAX_SPEED,0,RIGHT_TRIM));
  digitalWrite(IN1, LOW);  digitalWrite(IN2, HIGH);
  digitalWrite(IN3, HIGH); digitalWrite(IN4, LOW);
}

void rawRight() {
  setMotorSpeeds(map(speedValue,0,MAX_SPEED,0,LEFT_TRIM), map(speedValue,0,MAX_SPEED,0,RIGHT_TRIM));
  digitalWrite(IN1, HIGH); digitalWrite(IN2, LOW);
  digitalWrite(IN3, LOW);  digitalWrite(IN4, HIGH);
}

// ─── Movement Commands ─────────────────────────────────────────
void moveForward() {
  if (readDistance() <= safeDistance) {
    Serial.println("  [BLOCKED] Obstacle — stopping!"); stopMotors(); return;
  }
  movingForward = true;
  smoothAccelTo(baseSpeed);
  rawForward();
  logMove('F', 0);
  lastCommandTime = millis();
}

void moveBackward() {
  movingForward = false;
  smoothAccelTo(baseSpeed);
  rawBackward();
  logMove('B', 0);
  lastCommandTime = millis();
}

void turnLeft() {
  movingForward = false;
  rawLeft(); delay(TURN_90_MS); stopMotors();
  logMove('L', TURN_90_MS);
  lastCommandTime = millis();
}

void turnRight() {
  movingForward = false;
  rawRight(); delay(TURN_90_MS); stopMotors();
  logMove('R', TURN_90_MS);
  lastCommandTime = millis();
}

void speedUp()   { baseSpeed = min(baseSpeed+20, MAX_SPEED); speedValue = baseSpeed; Serial.print("  Speed UP: ");   Serial.println(speedValue); }
void slowDown()  { baseSpeed = max(baseSpeed-20, MIN_SPEED); speedValue = baseSpeed; Serial.print("  Speed DOWN: "); Serial.println(speedValue); }

// ─── Auto Avoidance ────────────────────────────────────────────
void autoAvoid() {
  Serial.println("  [AVOID] Obstacle! Auto-avoiding...");
  stopMotors(); delay(200);
  movingForward = false;
  rawBackward(); delay(600); stopMotors(); delay(200);
  rawRight(); delay(TURN_90_MS); stopMotors(); delay(200);
  long dist = readDistance();
  if (dist <= safeDistance) {
    rawLeft(); delay(TURN_180_MS); stopMotors(); delay(200);
    dist = readDistance();
  }
  if (dist > safeDistance) {
    Serial.println("  [AVOID] Clear — resuming.");
    movingForward = true;
    smoothAccelTo(baseSpeed);
    rawForward();
  } else {
    Serial.println("  [AVOID] All blocked — stopping.");
    stopMotors(); movingForward = false;
  }
}

// ─── Proportional Braking Update ──────────────────────────────
void updateProportionalBraking() {
  if (!movingForward || routineRunning) return;
  int propSpeed = getProportionalSpeed();
  if (propSpeed == 0) {
    Serial.println("  [PROP] Too close — auto avoiding!");
    stopMotors(); autoAvoid(); return;
  }
  if (propSpeed != speedValue) {
    speedValue = propSpeed;
    setMotorSpeeds(map(speedValue,0,MAX_SPEED,0,LEFT_TRIM), map(speedValue,0,MAX_SPEED,0,RIGHT_TRIM));
  }
}

// ─── Stuck Detection ───────────────────────────────────────────
void checkStuck() {
  if (!movingForward || routineRunning) return;
  unsigned long now = millis();
  if (now - lastStuckCheck < STUCK_CHECK_MS) return;
  lastStuckCheck = now;
  long dist  = readDistance();
  long delta = abs(dist - lastStuckDist);
  if (delta < STUCK_DIST_DELTA && dist < 100) {
    Serial.println("  [STUCK] Detected — auto-avoiding!");
    autoAvoid();
  }
  lastStuckDist = dist;
}

// ─── Watchdog ──────────────────────────────────────────────────
void checkWatchdog() {
  if (!movingForward && !routineRunning) return;
  if (millis() - lastCommandTime > WATCHDOG_TIMEOUT) {
    Serial.println("  [WATCHDOG] 30s no command — stopping!");
    stopMotors(); patrolActive = false; wallFollowActive = false;
  }
}

// ─── Patrol Mode ───────────────────────────────────────────────
void runPatrol() {
  if (!patrolActive) return;
  routineRunning = true;
  Serial.println("  [PATROL] Square loop...");
  for (int side = 0; side < 4; side++) {
    if (!patrolActive) break;
    movingForward = true; rawForward();
    unsigned long driveStart = millis();
    while (millis() - driveStart < 1000) {
      if (readDistance() <= safeDistance) { Serial.println("  [PATROL] Obstacle — skipping."); break; }
      delay(50);
    }
    stopMotors(); movingForward = false; delay(200);
    if (!patrolActive) break;
    rawRight(); delay(TURN_90_MS); stopMotors(); delay(200);
  }
  if (!patrolActive) routineRunning = false;
  else Serial.println("  [PATROL] Loop complete — repeating.");
}

// ─── Wall Following ────────────────────────────────────────────
const int WALL_TARGET = 30;
const int WALL_TOL    = 5;

void runWallFollow() {
  if (!wallFollowActive) return;
  routineRunning = true;
  Serial.println("  [WALL] Following wall at 30cm...");
  while (wallFollowActive) {
    long dist = readDistance();
    if      (dist < WALL_TARGET - WALL_TOL) { rawRight(); delay(80); stopMotors(); }
    else if (dist > WALL_TARGET + WALL_TOL) { rawLeft();  delay(80); stopMotors(); }
    else { movingForward = true; rawForward(); }
    delay(100);
  }
  stopMotors(); movingForward = false; routineRunning = false;
  Serial.println("  [WALL] Stopped.");
}

// ─── Return to Start ───────────────────────────────────────────
char reverseCmd(char cmd) {
  switch (cmd) {
    case 'F': return 'B'; case 'B': return 'F';
    case 'L': return 'R'; case 'R': return 'L';
    default:  return 'S';
  }
}

void returnToStart() {
  if (moveCount == 0) { Serial.println("  [RETURN] No moves logged."); return; }
  Serial.print("  [RETURN] Replaying "); Serial.print(moveCount); Serial.println(" moves...");
  logging = false; routineRunning = true;
  for (int i = moveCount - 1; i >= 0; i--) {
    char rev = reverseCmd(moveLog[i].cmd);
    unsigned long dur = moveLog[i].duration > 0 ? moveLog[i].duration : 600;
    switch (rev) {
      case 'F': rawForward();  break;
      case 'B': rawBackward(); break;
      case 'L': rawLeft();     break;
      case 'R': rawRight();    break;
    }
    delay(dur); stopMotors(); delay(150);
  }
  moveCount = 0; logging = true; routineRunning = false;
  Serial.println("  [RETURN] Back at start.");
}

// ─── Special Routines ──────────────────────────────────────────
void doCircle() {
  routineRunning = true; movingForward = false;
  setMotorSpeeds(LEFT_TRIM, 0);
  digitalWrite(IN1,HIGH); digitalWrite(IN2,LOW);
  digitalWrite(IN3,LOW);  digitalWrite(IN4,LOW);
  delay(CIRCLE_MS); stopMotors();
  routineRunning = false; Serial.println("  [CIRCLE] Done.");
}

void doTurnAround() {
  routineRunning = true; movingForward = false;
  rawRight(); delay(TURN_180_MS); stopMotors();
  routineRunning = false; Serial.println("  [TURN AROUND] Done.");
}

void doDance() {
  routineRunning = true; movingForward = false;
  for (int i = 0; i < 3; i++) {
    rawLeft(); delay(300); stopMotors(); delay(100);
    rawRight(); delay(300); stopMotors(); delay(100);
  }
  stopMotors(); routineRunning = false; Serial.println("  [DANCE] Done.");
}

void doZigZag() {
  routineRunning = true; movingForward = false;
  for (int i = 0; i < 4; i++) {
    rawLeft();    delay(TURN_90_MS/2); stopMotors(); delay(50);
    rawForward(); delay(400);          stopMotors(); delay(50);
    rawRight();   delay(TURN_90_MS/2); stopMotors(); delay(50);
    rawForward(); delay(400);          stopMotors(); delay(50);
  }
  stopMotors(); routineRunning = false; Serial.println("  [ZIGZAG] Done.");
}

void doScan() {
  routineRunning = true; movingForward = false; stopMotors();
  Serial.println("  [SCAN] Scanning...");
  for (int i = 0; i < 5; i++) {
    lastDistanceRead = 0;
    long d = readDistance();
    Serial.print("  Reading["); Serial.print(i+1); Serial.print("]: ");
    Serial.print(d); Serial.println(" cm");
    delay(300);
  }
  routineRunning = false; Serial.println("  [SCAN] Done.");
}

void doPanic() {
  routineRunning = true; movingForward = false;
  for (int i = 0; i < 6; i++) {
    rawForward(); delay(120); stopMotors(); delay(50);
    rawBackward();delay(120); stopMotors(); delay(50);
    rawLeft();    delay(120); stopMotors(); delay(50);
    rawRight();   delay(120); stopMotors(); delay(50);
  }
  stopMotors(); routineRunning = false; Serial.println("  [PANIC] Done.");
}

void doSneak() {
  routineRunning = true;
  unsigned long start = millis();
  while (millis() - start < 2000) {
    if (readDistance() <= safeDistance) break;
    setMotorSpeeds(90, 90);
    digitalWrite(IN1,HIGH); digitalWrite(IN2,LOW);
    digitalWrite(IN3,HIGH); digitalWrite(IN4,LOW);
    delay(80); stopMotors(); delay(20);
  }
  stopMotors(); routineRunning = false; Serial.println("  [SNEAK] Done.");
}

void doCharge() {
  routineRunning = true;
  if (readDistance() > safeDistance) {
    setMotorSpeeds(255, 255);
    digitalWrite(IN1,HIGH); digitalWrite(IN2,LOW);
    digitalWrite(IN3,HIGH); digitalWrite(IN4,LOW);
    delay(800); stopMotors();
  } else { Serial.println("  [CHARGE] Blocked!"); }
  routineRunning = false; Serial.println("  [CHARGE] Done.");
}

// ─── WiFi Reconnect ────────────────────────────────────────────
void reconnectWiFi() {
  stopMotors(); patrolActive = false; wallFollowActive = false;
  Serial.println("  [WiFi] Reconnecting...");
  WiFi.begin(ssid, pass);
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  delay(2000);
  while (WiFi.localIP() == IPAddress(0,0,0,0)) { delay(500); Serial.print("*"); }
  Serial.println("\n  [WiFi] Reconnected!");
  Serial.print("  [WiFi] IP: "); Serial.println(WiFi.localIP());
}

// ─── Status JSON Response ──────────────────────────────────────
// Python dashboard polls this to get live robot status
void sendStatus(WiFiClient &client) {
  long dist = readDistance();
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: application/json");
  client.println("Access-Control-Allow-Origin: *");
  client.println("Connection: close");
  client.println();
  client.print("{");
  client.print("\"distance\":"); client.print(dist == 999 ? 0 : dist); client.print(",");
  client.print("\"speed\":"); client.print(speedValue); client.print(",");
  client.print("\"moving\":"); client.print(movingForward ? "true" : "false"); client.print(",");
  client.print("\"patrol\":"); client.print(patrolActive ? "true" : "false"); client.print(",");
  client.print("\"wallFollow\":"); client.print(wallFollowActive ? "true" : "false"); client.print(",");
  client.print("\"routine\":"); client.print(routineRunning ? "true" : "false"); client.print(",");
  client.print("\"moves\":"); client.print(moveCount); client.print(",");
  client.print("\"queue\":"); client.print(queueCount); client.print(",");
  client.print("\"uptime\":"); client.print(millis() / 1000);
  client.print("}");
}

// ─── Command Dispatcher ────────────────────────────────────────
void handleCommand(String cmd) {
  Serial.print("  CMD: "); Serial.println(cmd);
  lastCommandTime = millis();
  if      (cmd == "F")    moveForward();
  else if (cmd == "B")    moveBackward();
  else if (cmd == "L")    turnLeft();
  else if (cmd == "R")    turnRight();
  else if (cmd == "S")  { stopMotors(); patrolActive = false; wallFollowActive = false; }
  else if (cmd == "X")    speedUp();
  else if (cmd == "x")    slowDown();
  else if (cmd == "T")    doTurnAround();
  else if (cmd == "C")    doCircle();
  else if (cmd == "D")    doDance();
  else if (cmd == "Z")    doZigZag();
  else if (cmd == "SCN")  doScan();
  else if (cmd == "CHG")  doCharge();
  else if (cmd == "SNK")  doSneak();
  else if (cmd == "DFT")  stopMotors();
  else if (cmd == "PNC")  doPanic();
  else if (cmd == "RTS")  returnToStart();
  else if (cmd == "PTRL") { patrolActive = true;  Serial.println("  [PATROL] ON"); }
  else if (cmd == "PTRLS"){ patrolActive = false; stopMotors(); Serial.println("  [PATROL] OFF"); }
  else if (cmd == "WFON") { wallFollowActive = true;  Serial.println("  [WALL] ON"); }
  else if (cmd == "WFOFF"){ wallFollowActive = false; stopMotors(); Serial.println("  [WALL] OFF"); }
  else { Serial.print("  [UNKNOWN]: "); Serial.println(cmd); }
}

// ─── Setup ─────────────────────────────────────────────────────
void setup() {
  pinMode(IN1,OUTPUT); pinMode(IN2,OUTPUT);
  pinMode(IN3,OUTPUT); pinMode(IN4,OUTPUT);
  pinMode(ENA,OUTPUT); pinMode(ENB,OUTPUT);
  pinMode(TRIG,OUTPUT); pinMode(ECHO,INPUT);

  Serial.begin(9600);
  Serial.println("==============================================");
  Serial.println("   WIFI VOICE ROBOT — FULL BUILD");
  Serial.println("==============================================");

  Serial.print("Connecting to WiFi");
  WiFi.begin(ssid, pass);
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  delay(2000);
  while (WiFi.localIP() == IPAddress(0,0,0,0)) { delay(500); Serial.print("*"); }

  Serial.println("\n[WiFi] Connected!");
  Serial.print("[WiFi] IP: "); Serial.println(WiFi.localIP());
  server.begin();
  Serial.println("[Server] Ready!\n");
  Serial.print("[Speed] Default: "); Serial.println(speedValue);

  lastCommandTime = millis();
  lastStuckCheck  = millis();
}

// ─── Main Loop ─────────────────────────────────────────────────
void loop() {

  if (WiFi.status() != WL_CONNECTED) { reconnectWiFi(); return; }

  checkWatchdog();
  updateProportionalBraking();
  checkStuck();

  if (patrolActive    && !routineRunning) runPatrol();
  if (wallFollowActive && !routineRunning) runWallFollow();

  if (!routineRunning && queueCount > 0) {
    String nextCmd = queuePop();
    if (nextCmd.length() > 0) handleCommand(nextCmd);
  }

  WiFiClient client = server.available();
  if (client) {
    client.setTimeout(500);
    String request = client.readStringUntil('\r');
    client.flush();

    // Status endpoint — Python dashboard polls this
    if (request.indexOf("GET /status") != -1) {
      sendStatus(client);
      client.stop();
      return;
    }

    long distance = readDistance();
    String cmd = "";
    int slashIdx = request.indexOf('/');
    int spaceIdx = request.indexOf(' ', slashIdx);
    if (slashIdx != -1 && spaceIdx != -1) {
      cmd = request.substring(slashIdx + 1, spaceIdx);
      cmd.trim();
    }

    if (cmd.length() > 0) {
      if (routineRunning && cmd != "S") {
        queuePush(cmd) ? Serial.print("  [QUEUE] Queued: ") : Serial.print("  [QUEUE] Full: ");
        Serial.println(cmd);
      } else {
        handleCommand(cmd);
      }
    }

    client.println("HTTP/1.1 200 OK");
    client.println("Content-Type: text/plain");
    client.println("Access-Control-Allow-Origin: *");
    client.println("Connection: close");
    client.println();
    client.print("CMD:"); client.print(cmd);
    client.print(" DIST:"); client.print(distance);
    client.print(" SPEED:"); client.print(speedValue);
    client.print(" QUEUE:"); client.println(queueCount);
    client.stop();
  }
}
