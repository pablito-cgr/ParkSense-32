#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <ESP32Servo.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

// ======================================================
// CONFIGURACION DE RED WIFI Y SERVIDOR WEB (RENDER)
// ======================================================

const char* WIFI_SSID     = "PB";                   // Nombre de tu red WiFi (2.4 GHz)
const char* WIFI_PASSWORD = ".C@rgran#0702651027";  // Clave de tu red WiFi

// URL completa del servidor alojado en Render (sin barra al final)
const char* SERVER_URL = "https://parksense-32.onrender.com";

// Cada cuanto se envian y consultan los datos con la web
const unsigned long INTERVALO_ENVIO_MS = 500;

// Si el envio falla (sin WiFi o servidor durmiendo), espera esto antes de reintentar
const unsigned long ESPERA_TRAS_FALLO_MS = 3000;

// Cada cuanto intenta reconectar el WiFi si se pierde
const unsigned long REINTENTO_WIFI_MS = 10000;

unsigned long ultimoIntentoWiFi = 0;

// ======================================================
// CONFIGURACION DE LA PANTALLA LCD
// ======================================================

LiquidCrystal_I2C lcd(0x27, 16, 2);

const int PIN_SDA = 21;
const int PIN_SCL = 22;

// Mensajes en pantalla cuando alguien se registra
// 0 = ninguno, 1 = registro entrada, 2 = salida validada, 3 = auto ya entro
// (la tarea web solo avisa; el LCD se dibuja desde el loop)
volatile int eventoLcd = 0;

const unsigned long DURACION_MENSAJE_LCD_MS = 4000;
unsigned long mensajeLcdHasta = 0;
bool mostrandoMensaje = false;

int libresPantalla = 4;
int ocupadasPantalla = 0;

// Escribe un texto en una fila y rellena con espacios hasta 16 caracteres
void escribirLinea(int fila, const char* texto) {
  lcd.setCursor(0, fila);
  int n = 0;
  while (texto[n] != '\0' && n < 16) {
    lcd.print(texto[n]);
    n++;
  }
  while (n < 16) {
    lcd.print(' ');
    n++;
  }
}

// Muestra el mensaje de evento (si hay) o el conteo normal de plazas
void refrescarPantalla() {
  if (eventoLcd != 0) {
    int evento = eventoLcd;
    eventoLcd = 0;

    if (evento == 1) {
      escribirLinea(0, "Registro exitoso");
      escribirLinea(1, "Pase, entrada");
    } else if (evento == 2) {
      escribirLinea(0, "Salida validada");
      escribirLinea(1, "Pase, salida");
    } else if (evento == 3) {
      escribirLinea(0, "Bienvenido!");
      escribirLinea(1, "Barrera cerrada");
    }

    mensajeLcdHasta = millis() + DURACION_MENSAJE_LCD_MS;
    mostrandoMensaje = true;
    return;
  }

  if (mostrandoMensaje) {
    if (millis() < mensajeLcdHasta) {
      return;
    }
    mostrandoMensaje = false;
  }

  char linea0[17];
  char linea1[17];
  snprintf(linea0, sizeof(linea0), "Libres: %d de 4", libresPantalla);
  snprintf(linea1, sizeof(linea1), "Ocupadas: %d", ocupadasPantalla);
  escribirLinea(0, linea0);
  escribirLinea(1, linea1);
}

// ======================================================
// CONFIGURACION DEL PARQUEADERO
// ======================================================

const int CANTIDAD_PLAZAS = 4;

const int pinesTrig[CANTIDAD_PLAZAS] = {
  13,  // Plaza 1
  13,  // Plaza 2
  13,  // Plaza 3
  13   // Plaza 4
};

const int pinesEcho[CANTIDAD_PLAZAS] = {
  34,  // Plaza 1
  35,  // Plaza 2
  32,  // Plaza 3
  33   // Plaza 4
};

const int pinesLedVerde[CANTIDAD_PLAZAS] = {
  4,   // Plaza 1
  16,  // Plaza 2
  17,  // Plaza 3
  18   // Plaza 4
};

const int pinesLedRojo[CANTIDAD_PLAZAS] = {
  19,  // Plaza 1
  23,  // Plaza 2
  25,  // Plaza 3
  5    // Plaza 4
};

float distancias[CANTIDAD_PLAZAS];
bool plazasOcupadas[CANTIDAD_PLAZAS];

const float DISTANCIA_OCUPADA_CM = 12.0;
const float DISTANCIA_MINIMA_CM = 2.0;
const unsigned long TIEMPO_MAXIMO_ECO = 30000;

// ======================================================
// CONFIGURACION DE LAS BARRERAS (ENTRADA Y SALIDA)
// ======================================================

const bool BARRERAS_ACTIVAS = true;

const int PIN_TRIG_BARRERAS = 2;
const int PIN_ECHO_ENTRADA = 36;
const int PIN_ECHO_SALIDA = 39;

const int PIN_SERVO_ENTRADA = 15;
const int PIN_SERVO_SALIDA = 12;

// Angulos de los servos
const int ANGULO_CERRADA = 90;           // barrera cerrada (baja), entrada y salida
const int ANGULO_ENTRADA_ABIERTA = 180;  // entrada abierta: 90 -> 180
const int ANGULO_SALIDA_ABIERTA = 0;     // salida abierta: 90 -> 0

const float DISTANCIA_BARRERA_CM = 10.0;
const int DETECCIONES_PARA_ABRIR = 2;
const int DETECCIONES_PARA_CONFIRMAR = 2;  // lecturas seguidas para confirmar que hay un auto en la entrada
const unsigned long TIEMPO_CIERRE_MS = 1500;       // espera despues de que el auto ya paso
const unsigned long TIEMPO_MAX_ABIERTA_MS = 30000; // limite si el auto se queda parado frente al sensor

Servo servoEntrada;
Servo servoSalida;

bool entradaAbierta = false;
bool salidaAbierta = false;

bool modoManualEntrada = false;
bool modoManualSalida = false;

bool vehiculoVistoEntrada = false;
bool vehiculoVistoSalida = false;

unsigned long tiempoAperturaEntrada = 0;
unsigned long tiempoAperturaSalida = 0;

const unsigned long TIEMPO_MAX_ESPERA_MS = 10000;

int deteccionesEntrada = 0;
int deteccionesSalida = 0;

unsigned long ultimoVehiculoEntrada = 0;
unsigned long ultimoVehiculoSalida = 0;

bool rechazoMostrado = false;

float distanciaEntrada = -1;
float distanciaSalida = -1;

// ------------------------------------------------------
// SENSOR INFRARROJO Y BUZZER (suena solo si el IR detecta)
// ------------------------------------------------------

const int PIN_IR_SALIDA = 14;
const int PIN_BUZZER = 27;

const int NIVEL_IR_DETECTA = LOW;
const int NIVEL_BUZZER_ON = LOW;
const int NIVEL_BUZZER_OFF = HIGH;

const unsigned long PERIODO_PITIDO_MS = 250;

// ------------------------------------------------------
// MOVIMIENTO SUAVE DE LOS SERVOS
// ------------------------------------------------------

const int PAUSA_PASO_MS = 20;

volatile int objetivoEntrada = ANGULO_CERRADA;
volatile int objetivoSalida = ANGULO_CERRADA;

int actualEntrada = ANGULO_CERRADA;
int actualSalida = ANGULO_CERRADA;

// ------------------------------------------------------
// FUNCIONES DE ANGULO: aqui se aplican los angulos
// ------------------------------------------------------

// Entrada: 90 -> 180 (abrir) / 180 -> 90 (cerrar)
void abrirBarreraEntrada() {
  objetivoEntrada = ANGULO_ENTRADA_ABIERTA;
  entradaAbierta = true;
}

void cerrarBarreraEntrada() {
  objetivoEntrada = ANGULO_CERRADA;
  entradaAbierta = false;
  modoManualEntrada = false;
  vehiculoVistoEntrada = false;
  deteccionesEntrada = 0;
}

// Salida: 90 -> 0 (abrir) / 0 -> 90 (cerrar)
void abrirBarreraSalida() {
  objetivoSalida = ANGULO_SALIDA_ABIERTA;
  salidaAbierta = true;
}

void cerrarBarreraSalida() {
  objetivoSalida = ANGULO_CERRADA;
  salidaAbierta = false;
  modoManualSalida = false;
  vehiculoVistoSalida = false;
  deteccionesSalida = 0;
}

void tareaServos(void* parametro) {
  for (;;) {
    if (actualEntrada < objetivoEntrada) {
      actualEntrada++;
      servoEntrada.write(actualEntrada);
    } else if (actualEntrada > objetivoEntrada) {
      actualEntrada--;
      servoEntrada.write(actualEntrada);
    }

    if (actualSalida < objetivoSalida) {
      actualSalida++;
      servoSalida.write(actualSalida);
    } else if (actualSalida > objetivoSalida) {
      actualSalida--;
      servoSalida.write(actualSalida);
    }

    // El buzzer suena SOLO mientras el infrarrojo detecta un obstaculo
    bool irDetecta = (digitalRead(PIN_IR_SALIDA) == NIVEL_IR_DETECTA);

    // Diagnostico: avisa por Serial solo cuando cambia el estado del IR
    static int irAnterior = -1;
    if ((int)irDetecta != irAnterior) {
      irAnterior = (int)irDetecta;
      Serial.print("[IR] pin 14 = ");
      Serial.print(digitalRead(PIN_IR_SALIDA) == HIGH ? "HIGH" : "LOW");
      Serial.println(irDetecta ? " -> DETECTA (buzzer ON)" : " -> LIBRE (buzzer OFF)");
    }

    if (irDetecta) {
      bool encendido = ((millis() / PERIODO_PITIDO_MS) % 2) == 0;
      digitalWrite(PIN_BUZZER, encendido ? NIVEL_BUZZER_ON : NIVEL_BUZZER_OFF);
    } else {
      digitalWrite(PIN_BUZZER, NIVEL_BUZZER_OFF);
    }

    vTaskDelay(PAUSA_PASO_MS / portTICK_PERIOD_MS);
  }
}

// ======================================================
// FUNCIONES DE WIFI
// ======================================================

void iniciarWiFi() {
  Serial.println();
  Serial.print("Conectando a la red WiFi: ");
  Serial.println(WIFI_SSID);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int intentos = 0;
  while (WiFi.status() != WL_CONNECTED && intentos < 20) {
    delay(500);
    Serial.print(".");
    intentos++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n[WiFi] Conectado.");
    Serial.print("[WiFi] IP de la ESP32: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("\n[WiFi] Sin conexion. El sistema sigue funcionando sin la web.");
  }
}

void revisarWiFi() {
  if (WiFi.status() == WL_CONNECTED) {
    return;
  }

  if (millis() - ultimoIntentoWiFi >= REINTENTO_WIFI_MS) {
    ultimoIntentoWiFi = millis();
    Serial.println("[WiFi] Sin conexion. Reintentando...");
    WiFi.disconnect();
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }
}

// ======================================================
// ENVIAR EL ESTADO A LA WEB EN RENDER (HTTPS POST)
// ======================================================

bool enviarEstadoWeb() {
  if (WiFi.status() != WL_CONNECTED) {
    return false;
  }

  // static: la conexion segura se mantiene abierta entre envios (mucho mas rapido)
  static WiFiClientSecure client;
  static HTTPClient http;
  static bool iniciado = false;

  if (!iniciado) {
    client.setInsecure(); // Permite HTTPS hacia Render sin certificado raiz
    http.setReuse(true);  // keep-alive: no repite el handshake TLS en cada POST
    iniciado = true;
  }

  String url = String(SERVER_URL) + "/api/estado";

  http.setConnectTimeout(5000);
  http.setTimeout(5000);
  http.begin(client, url);
  http.addHeader("Content-Type", "application/json");

  String json = "{\"plazas\":[";

  for (int i = 0; i < CANTIDAD_PLAZAS; i++) {
    json += "{\"id\":" + String(i + 1) + ",";

    if (distancias[i] < 0) {
      json += "\"distancia\":-1,";
    } else {
      json += "\"distancia\":" + String(distancias[i], 1) + ",";
    }

    json += "\"ocupada\":" + String(plazasOcupadas[i] ? "true" : "false");
    json += "}";

    if (i < CANTIDAD_PLAZAS - 1) {
      json += ",";
    }
  }

  json += "],\"barreras\":{\"entrada\":\"";
  json += (entradaAbierta ? "abierta" : "cerrada");
  json += "\",\"salida\":\"";
  json += (salidaAbierta ? "abierta" : "cerrada");
  json += "\"}}";

  int codigo = http.POST(json);
  String respuesta = "";
  if (codigo == 200 || codigo == 201) {
    respuesta = http.getString();
  }
  http.end();

  if (codigo == 200 || codigo == 201) {

    // ---------------- ENTRADA ----------------
    if (respuesta.indexOf("\"entrada\":\"abrir_auto\"") >= 0) {
      // Si ya esta abierta por el kiosco, se ignora la orden repetida
      bool yaAbiertaAuto = (entradaAbierta == true && modoManualEntrada == false);

      if (!yaAbiertaAuto) {
        // El usuario se registro en el kiosco: la barrera SUBE (90 -> 180)
        abrirBarreraEntrada();
        modoManualEntrada = false;
        vehiculoVistoEntrada = false;
        deteccionesEntrada = 0;
        tiempoAperturaEntrada = millis();
        ultimoVehiculoEntrada = millis();
        eventoLcd = 1;  // mensaje en la pantalla
        Serial.println("[WEB] Kiosco ordeno ABRIR barrera de ENTRADA (cierra cuando el auto pase)");
      }
    } else if (respuesta.indexOf("\"entrada\":\"abrir\"") >= 0) {
      abrirBarreraEntrada();
      modoManualEntrada = true;
      Serial.println("[WEB] Admin ordeno SUBIR barrera de ENTRADA");
    } else if (respuesta.indexOf("\"entrada\":\"cerrar\"") >= 0) {
      cerrarBarreraEntrada();
      Serial.println("[WEB] Admin ordeno BAJAR barrera de ENTRADA");
    }

    // ---------------- SALIDA ----------------
    if (respuesta.indexOf("\"salida\":\"abrir_auto\"") >= 0) {
      bool yaAbiertaAuto = (salidaAbierta == true && modoManualSalida == false);

      if (!yaAbiertaAuto) {
        abrirBarreraSalida();
        modoManualSalida = false;
        vehiculoVistoSalida = false;
        tiempoAperturaSalida = millis();
        ultimoVehiculoSalida = millis();
        eventoLcd = 2;  // mensaje en la pantalla
        Serial.println("[WEB] Kiosco ordeno ABRIR barrera de SALIDA (cierra al pasar vehiculo)");
      }
    } else if (respuesta.indexOf("\"salida\":\"abrir\"") >= 0) {
      abrirBarreraSalida();
      modoManualSalida = true;
      Serial.println("[WEB] Admin ordeno SUBIR barrera de SALIDA");
    } else if (respuesta.indexOf("\"salida\":\"cerrar\"") >= 0) {
      cerrarBarreraSalida();
      Serial.println("[WEB] Admin ordeno BAJAR barrera de SALIDA");
    }

    return true;
  }

  Serial.print("[HTTPS] No se pudo enviar a Render. Codigo: ");
  Serial.println(codigo);
  return false;
}

// Tarea que envia a la web sin frenar la lectura de sensores
void tareaWeb(void* parametro) {
  for (;;) {
    bool ok = enviarEstadoWeb();
    vTaskDelay((ok ? INTERVALO_ENVIO_MS : ESPERA_TRAS_FALLO_MS) / portTICK_PERIOD_MS);
  }
}

// ======================================================
// FUNCION PARA MEDIR LA DISTANCIA
// ======================================================

float medirDistancia(int pinTrig, int pinEcho) {
  digitalWrite(pinTrig, LOW);
  delayMicroseconds(2);

  digitalWrite(pinTrig, HIGH);
  delayMicroseconds(10);
  digitalWrite(pinTrig, LOW);

  unsigned long duracion = pulseIn(pinEcho, HIGH, TIEMPO_MAXIMO_ECO);

  if (duracion == 0) {
    return -1;
  }

  float distancia = duracion * 0.0343 / 2.0;
  return distancia;
}

float obtenerDistanciaPromedio(int pinTrig, int pinEcho) {
  const int CANTIDAD_LECTURAS = 3;
  float suma = 0;
  int lecturasValidas = 0;

  for (int lectura = 0; lectura < CANTIDAD_LECTURAS; lectura++) {
    float distancia = medirDistancia(pinTrig, pinEcho);

    if (distancia >= DISTANCIA_MINIMA_CM) {
      suma = suma + distancia;
      lecturasValidas++;
    }
    delay(30);
  }

  if (lecturasValidas == 0) {
    return -1;
  }

  return suma / lecturasValidas;
}

bool detectarVehiculo(float distancia) {
  if (distancia < 0) {
    return false;
  }

  if (distancia >= DISTANCIA_MINIMA_CM && distancia <= DISTANCIA_OCUPADA_CM) {
    return true;
  }

  return false;
}

int contarLibres() {
  int libres = 0;
  for (int plaza = 0; plaza < CANTIDAD_PLAZAS; plaza++) {
    if (plazasOcupadas[plaza] == false) {
      libres++;
    }
  }
  return libres;
}

void actualizarLeds(int numeroPlaza, bool ocupada) {
  if (ocupada == true) {
    digitalWrite(pinesLedVerde[numeroPlaza], LOW);
    digitalWrite(pinesLedRojo[numeroPlaza], HIGH);
  } else {
    digitalWrite(pinesLedVerde[numeroPlaza], HIGH);
    digitalWrite(pinesLedRojo[numeroPlaza], LOW);
  }
}

// ======================================================
// BARRERA DE ENTRADA Y SALIDA
// ======================================================

bool detectarVehiculoBarrera(float distancia) {
  if (distancia >= DISTANCIA_MINIMA_CM && distancia <= DISTANCIA_BARRERA_CM) {
    return true;
  }
  return false;
}

// ENTRADA:
// 1) El kiosco abre la barrera (90 -> 180) cuando el usuario se registra.
// 2) El sensor de entrada confirma al auto (2 lecturas seguidas).
// 3) Cuando el auto ya paso (el sensor deja de verlo TIEMPO_CIERRE_MS),
//    la barrera se cierra (180 -> 90).
// 4) Si nadie pasa en TIEMPO_MAX_ESPERA_MS, se cierra igual.
void gestionarEntrada() {
  distanciaEntrada = medirDistancia(PIN_TRIG_BARRERAS, PIN_ECHO_ENTRADA);
  bool hayVehiculo = detectarVehiculoBarrera(distanciaEntrada);

  // Si el admin la subio manualmente, no se cierra sola
  if (entradaAbierta == true && modoManualEntrada == true) {
    return;
  }

  if (entradaAbierta == true) {
    if (hayVehiculo == true) {
      deteccionesEntrada++;

      if (deteccionesEntrada >= DETECCIONES_PARA_CONFIRMAR) {
        vehiculoVistoEntrada = true;
      }
      ultimoVehiculoEntrada = millis();

      // Seguridad: el auto se quedo parado demasiado tiempo frente al sensor
      if (vehiculoVistoEntrada && millis() - tiempoAperturaEntrada >= TIEMPO_MAX_ABIERTA_MS) {
        cerrarBarreraEntrada();
        Serial.println("ENTRADA: tiempo maximo - barrera CERRADA");
      }
    } else {
      if (vehiculoVistoEntrada == false) {
        deteccionesEntrada = 0;
      }

      bool pasoCompleto = vehiculoVistoEntrada && (millis() - ultimoVehiculoEntrada >= TIEMPO_CIERRE_MS);
      bool tiempoAgotadoSinVehiculo = !vehiculoVistoEntrada && (millis() - tiempoAperturaEntrada >= TIEMPO_MAX_ESPERA_MS);

      if (pasoCompleto) {
        cerrarBarreraEntrada();
        eventoLcd = 3;  // "Bienvenido!"
        Serial.println("ENTRADA: el vehiculo ya entro - barrera CERRADA");
      } else if (tiempoAgotadoSinVehiculo) {
        cerrarBarreraEntrada();
        Serial.println("ENTRADA: sin vehiculo - barrera CERRADA");
      }
    }
  }
}

void gestionarSalida() {
  distanciaSalida = medirDistancia(PIN_TRIG_BARRERAS, PIN_ECHO_SALIDA);
  bool hayVehiculo = detectarVehiculoBarrera(distanciaSalida);

  if (salidaAbierta == true && modoManualSalida == true) {
    return;
  }

  if (salidaAbierta == true) {
    if (hayVehiculo == true) {
      vehiculoVistoSalida = true;
      ultimoVehiculoSalida = millis();
    } else {
      bool pasoCompleto = vehiculoVistoSalida && (millis() - ultimoVehiculoSalida >= TIEMPO_CIERRE_MS);
      bool tiempoAgotadoSinVehiculo = !vehiculoVistoSalida && (millis() - tiempoAperturaSalida >= TIEMPO_MAX_ESPERA_MS);

      if (pasoCompleto || tiempoAgotadoSinVehiculo) {
        cerrarBarreraSalida();
        Serial.println("SALIDA: vehiculo paso / sin vehiculo - barrera CERRADA");
      }
    }
  }
}

void gestionarBarreras() {
  // La pantalla se refresca aqui tambien, para que el mensaje
  // de registro aparezca enseguida sin esperar al final del loop
  refrescarPantalla();

  if (BARRERAS_ACTIVAS == false) {
    return;
  }

  gestionarEntrada();
  delay(30);
  gestionarSalida();
}

// ======================================================
// MONITOR SERIAL
// ======================================================

void mostrarMonitorSerial(int plazasLibres, int plazasOcupadasCantidad) {
  Serial.println();
  Serial.println("================================");
  Serial.println(" ESTADO ACTUAL DEL PARQUEADERO");
  Serial.println("================================");

  for (int plaza = 0; plaza < CANTIDAD_PLAZAS; plaza++) {
    Serial.print("Plaza ");
    Serial.print(plaza + 1);
    Serial.print(": ");

    if (distancias[plaza] < 0) {
      Serial.print("sin lectura");
    } else {
      Serial.print(distancias[plaza], 1);
      Serial.print(" cm");
    }

    Serial.print(" - ");
    Serial.println(plazasOcupadas[plaza] ? "OCUPADA" : "LIBRE");
  }

  Serial.println("--------------------------------");
  Serial.print("Plazas libres: ");
  Serial.println(plazasLibres);
  Serial.print("Plazas ocupadas: ");
  Serial.println(plazasOcupadasCantidad);

  if (BARRERAS_ACTIVAS == true) {
    Serial.println("--------------------------------");
    Serial.print("Entrada: ");
    Serial.print(distanciaEntrada < 0 ? "sin lectura" : String(distanciaEntrada, 1) + " cm");
    Serial.print(" - barrera ");
    Serial.println(entradaAbierta ? "ABIERTA (180 grados)" : "CERRADA (90 grados)");

    Serial.print("Salida: ");
    Serial.print(distanciaSalida < 0 ? "sin lectura" : String(distanciaSalida, 1) + " cm");
    Serial.print(" - barrera ");
    Serial.println(salidaAbierta ? "ABIERTA (0 grados)" : "CERRADA (90 grados)");
  }
}

// ======================================================
// CONFIGURACION INICIAL Y LOOP
// ======================================================

void setup() {
  Serial.begin(115200);
  Wire.begin(PIN_SDA, PIN_SCL);

  lcd.init();
  lcd.backlight();
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("PARQUEADERO");
  lcd.setCursor(0, 1);
  lcd.print("INTELIGENTE");

  for (int plaza = 0; plaza < CANTIDAD_PLAZAS; plaza++) {
    pinMode(pinesTrig[plaza], OUTPUT);
    pinMode(pinesEcho[plaza], INPUT);
    pinMode(pinesLedVerde[plaza], OUTPUT);
    pinMode(pinesLedRojo[plaza], OUTPUT);

    digitalWrite(pinesTrig[plaza], LOW);
    digitalWrite(pinesLedVerde[plaza], LOW);
    digitalWrite(pinesLedRojo[plaza], LOW);

    plazasOcupadas[plaza] = false;
    distancias[plaza] = -1;
  }

  pinMode(PIN_TRIG_BARRERAS, OUTPUT);
  pinMode(PIN_ECHO_ENTRADA, INPUT);
  pinMode(PIN_ECHO_SALIDA, INPUT);
  digitalWrite(PIN_TRIG_BARRERAS, LOW);

  pinMode(PIN_IR_SALIDA, INPUT_PULLUP);  // evita que el pin flote si el modulo no lo mantiene fijo
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, NIVEL_BUZZER_OFF);

  ESP32PWM::allocateTimer(0);
  ESP32PWM::allocateTimer(1);

  servoEntrada.setPeriodHertz(50);
  servoSalida.setPeriodHertz(50);

  servoEntrada.attach(PIN_SERVO_ENTRADA, 500, 2400);
  servoSalida.attach(PIN_SERVO_SALIDA, 500, 2400);

  // Las dos barreras arrancan cerradas (90 grados)
  servoEntrada.write(ANGULO_CERRADA);
  servoSalida.write(ANGULO_CERRADA);

  xTaskCreate(tareaServos, "servos", 3072, NULL, 1, NULL);

  iniciarWiFi();

  xTaskCreate(tareaWeb, "web", 10240, NULL, 1, NULL);

  delay(2000);
  lcd.clear();
  Serial.println("Sistema de parqueadero iniciado.");
}

void loop() {
  int cantidadOcupadas = 0;

  for (int plaza = 0; plaza < CANTIDAD_PLAZAS; plaza++) {
    gestionarBarreras();

    distancias[plaza] = obtenerDistanciaPromedio(pinesTrig[plaza], pinesEcho[plaza]);
    plazasOcupadas[plaza] = detectarVehiculo(distancias[plaza]);
    actualizarLeds(plaza, plazasOcupadas[plaza]);

    if (plazasOcupadas[plaza] == true) {
      cantidadOcupadas++;
    }
  }

  int cantidadLibres = CANTIDAD_PLAZAS - cantidadOcupadas;

  libresPantalla = cantidadLibres;
  ocupadasPantalla = cantidadOcupadas;
  refrescarPantalla();

  mostrarMonitorSerial(cantidadLibres, cantidadOcupadas);
  gestionarBarreras();
  revisarWiFi();

  delay(50);
}