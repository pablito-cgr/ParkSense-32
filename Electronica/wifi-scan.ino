
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <ESP32Servo.h>
#include <WiFi.h>
#include <HTTPClient.h>

// ======================================================
// CONFIGURACION WIFI Y SERVIDOR WEB
// ======================================================

// false = funcionamiento local sin internet
// true = habilitar conexion con la pagina web
#define USAR_WIFI false

// Configuracion para Wokwi
const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASSWORD = "";

// Servidor Node.js
// Para Wokwi, el servidor debe estar accesible desde el simulador.
const char* SERVER_HOST = "host.wokwi.internal";
const int SERVER_PORT = 3000;

const unsigned long INTERVALO_ENVIO_MS = 800;
const unsigned long ESPERA_TRAS_FALLO_MS = 8000;
const unsigned long REINTENTO_WIFI_MS = 10000;

unsigned long ultimoEnvio = 0;
unsigned long esperaEnvioMs = INTERVALO_ENVIO_MS;
unsigned long ultimoIntentoWiFi = 0;

// ======================================================
// CONFIGURACION LCD
// ======================================================

LiquidCrystal_I2C lcd(0x27, 16, 2);

const int PIN_SDA = 21;
const int PIN_SCL = 22;

// ======================================================
// CONFIGURACION DEL PARQUEADERO
// ======================================================

const int CANTIDAD_PLAZAS = 4;

// TRIG compartido para los cuatro sensores
const int pinesTrig[CANTIDAD_PLAZAS] = {
  13, 13, 13, 13
};

// ECHO de cada plaza
const int pinesEcho[CANTIDAD_PLAZAS] = {
  34, 35, 32, 33
};

// LED verdes
const int pinesLedVerde[CANTIDAD_PLAZAS] = {
  4, 16, 17, 18
};

// LED rojos
const int pinesLedRojo[CANTIDAD_PLAZAS] = {
  19, 23, 25, 5
};

float distancias[CANTIDAD_PLAZAS];

bool plazasOcupadas[CANTIDAD_PLAZAS];

// Distancia para considerar ocupada una plaza
const float DISTANCIA_OCUPADA_CM = 12.0;

const float DISTANCIA_MINIMA_CM = 2.0;

const unsigned long TIEMPO_MAXIMO_ECO = 30000;

// ======================================================
// CONFIGURACION DE LOS SENSORES DE LAS BARRERAS
// ======================================================

const bool BARRERAS_ACTIVAS = true;

const int PIN_TRIG_BARRERAS = 2;

const int PIN_ECHO_ENTRADA = 36;  // VP
const int PIN_ECHO_SALIDA = 39;   // VN

// Servomotores
const int PIN_SERVO_ENTRADA = 15;
const int PIN_SERVO_SALIDA = 12;

const int ANGULO_CERRADA = 0;
const int ANGULO_ABIERTA = 90;

const float DISTANCIA_BARRERA_CM = 10.0;

const int DETECCIONES_PARA_ABRIR = 2;

const unsigned long TIEMPO_CIERRE_MS = 1500;
const unsigned long TIEMPO_MAX_ESPERA_MS = 10000;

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

int deteccionesEntrada = 0;
int deteccionesSalida = 0;

unsigned long ultimoVehiculoEntrada = 0;
unsigned long ultimoVehiculoSalida = 0;

float distanciaEntrada = -1;
float distanciaSalida = -1;

// ======================================================
// SENSOR ULTRASONICO DE CONTRAMANO Y BUZZER
// ======================================================

// El HC-SR04 reemplaza al sensor infrarrojo

const int PIN_TRIG_CONTRAMANO = 14;
const int PIN_ECHO_CONTRAMANO = 26;

// Buzzer tradicional de dos terminales
const int PIN_BUZZER = 27;

// Distancia para activar el buzzer
const float DISTANCIA_CONTRAMANO_CM = 10.0;

// Tiempo entre pitidos
const unsigned long PERIODO_PITIDO_MS = 250;

// Frecuencia del buzzer pasivo
const int FRECUENCIA_BUZZER = 2000;

volatile bool alarmaActiva = false;

float distanciaContramano = -1;

// ======================================================
// MOVIMIENTO SUAVE DE LOS SERVOMOTORES
// ======================================================

const int PAUSA_PASO_MS = 20;

volatile int objetivoEntrada = ANGULO_CERRADA;
volatile int objetivoSalida = ANGULO_CERRADA;

int actualEntrada = ANGULO_CERRADA;
int actualSalida = ANGULO_CERRADA;

// ======================================================
// TAREA DE LOS SERVOMOTORES Y BUZZER
// ======================================================

void tareaServos(void* parametro) {

  bool tonoEncendido = false;

  for (;;) {

    // Movimiento del servo de entrada

    if (actualEntrada < objetivoEntrada) {

      actualEntrada++;
      servoEntrada.write(actualEntrada);

    } else if (actualEntrada > objetivoEntrada) {

      actualEntrada--;
      servoEntrada.write(actualEntrada);

    }

    // Movimiento del servo de salida

    if (actualSalida < objetivoSalida) {

      actualSalida++;
      servoSalida.write(actualSalida);

    } else if (actualSalida > objetivoSalida) {

      actualSalida--;
      servoSalida.write(actualSalida);

    }

    // Control del buzzer

    if (alarmaActiva) {

      bool solicitarTono =
        ((millis() / PERIODO_PITIDO_MS) % 2) == 0;

      if (solicitarTono != tonoEncendido) {

        if (solicitarTono) {

          tone(PIN_BUZZER, FRECUENCIA_BUZZER);

        } else {

          noTone(PIN_BUZZER);

        }

        tonoEncendido = solicitarTono;
      }

    } else {

      if (tonoEncendido) {

        noTone(PIN_BUZZER);
        tonoEncendido = false;

      }
    }

    vTaskDelay(PAUSA_PASO_MS / portTICK_PERIOD_MS);
  }
}

// ======================================================
// FUNCIONES WIFI
// ======================================================

void iniciarWiFi() {

  Serial.println();
  Serial.println("Conectando a WiFi...");

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int intentos = 0;

  while (
    WiFi.status() != WL_CONNECTED &&
    intentos < 20
  ) {

    delay(500);
    Serial.print(".");
    intentos++;
  }

  if (WiFi.status() == WL_CONNECTED) {

    Serial.println("\n[WiFi] Conectado.");
    Serial.print("IP ESP32: ");
    Serial.println(WiFi.localIP());

  } else {

    Serial.println("\n[WiFi] Sin conexion.");
    Serial.println("El sistema seguira funcionando localmente.");

  }
}

// ======================================================
// REVISAR CONEXION WIFI
// ======================================================

void revisarWiFi() {

  if (WiFi.status() == WL_CONNECTED) {
    return;
  }

  if (
    millis() - ultimoIntentoWiFi >=
    REINTENTO_WIFI_MS
  ) {

    ultimoIntentoWiFi = millis();

    Serial.println("[WiFi] Reintentando conexion...");

    WiFi.disconnect();
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }
}

// ======================================================
// ENVIAR ESTADO A LA PAGINA WEB
// ======================================================

bool enviarEstadoWeb() {

  if (WiFi.status() != WL_CONNECTED) {
    return false;
  }

  HTTPClient http;

  String url =
    "http://" +
    String(SERVER_HOST) +
    ":" +
    String(SERVER_PORT) +
    "/api/estado";

  http.setConnectTimeout(1000);
  http.setTimeout(1000);

  http.begin(url);

  http.addHeader(
    "Content-Type",
    "application/json"
  );

  String json = "{\"plazas\":[";

  for (int i = 0; i < CANTIDAD_PLAZAS; i++) {

    json += "{\"id\":" + String(i + 1) + ",";

    if (distancias[i] < 0) {

      json += "\"distancia\":-1,";

    } else {

      json +=
        "\"distancia\":" +
        String(distancias[i], 1) +
        ",";

    }

    json +=
      "\"ocupada\":" +
      String(plazasOcupadas[i] ? "true" : "false");

    json += "}";

    if (i < CANTIDAD_PLAZAS - 1) {
      json += ",";
    }
  }

  json += "],\"barreras\":{\"entrada\":\"";

  json += entradaAbierta ? "abierta" : "cerrada";

  json += "\",\"salida\":\"";

  json += salidaAbierta ? "abierta" : "cerrada";

  json += "\"}}";

  int codigo = http.POST(json);

  String respuesta = "";

  if (codigo == 200 || codigo == 201) {
    respuesta = http.getString();
  }

  http.end();

  if (codigo == 200 || codigo == 201) {

    // COMANDOS DE ENTRADA

    if (
      respuesta.indexOf(
        "\"entrada\":\"abrir_auto\""
      ) >= 0
    ) {

      objetivoEntrada = ANGULO_ABIERTA;
      entradaAbierta = true;
      modoManualEntrada = false;

      vehiculoVistoEntrada = false;

      tiempoAperturaEntrada = millis();
      ultimoVehiculoEntrada = millis();

      Serial.println("[WEB] Entrada abierta automaticamente.");

    } else if (
      respuesta.indexOf(
        "\"entrada\":\"abrir\""
      ) >= 0
    ) {

      objetivoEntrada = ANGULO_ABIERTA;
      entradaAbierta = true;
      modoManualEntrada = true;

      Serial.println("[WEB] Entrada abierta manualmente.");

    } else if (
      respuesta.indexOf(
        "\"entrada\":\"cerrar\""
      ) >= 0
    ) {

      objetivoEntrada = ANGULO_CERRADA;
      entradaAbierta = false;
      modoManualEntrada = false;

      vehiculoVistoEntrada = false;

      Serial.println("[WEB] Entrada cerrada.");

    }

    // COMANDOS DE SALIDA

    if (
      respuesta.indexOf(
        "\"salida\":\"abrir_auto\""
      ) >= 0
    ) {

      objetivoSalida = ANGULO_ABIERTA;
      salidaAbierta = true;
      modoManualSalida = false;

      vehiculoVistoSalida = false;

      tiempoAperturaSalida = millis();
      ultimoVehiculoSalida = millis();

      Serial.println("[WEB] Salida abierta automaticamente.");

    } else if (
      respuesta.indexOf(
        "\"salida\":\"abrir\""
      ) >= 0
    ) {

      objetivoSalida = ANGULO_ABIERTA;
      salidaAbierta = true;
      modoManualSalida = true;

      Serial.println("[WEB] Salida abierta manualmente.");

    } else if (
      respuesta.indexOf(
        "\"salida\":\"cerrar\""
      ) >= 0
    ) {

      objetivoSalida = ANGULO_CERRADA;
      salidaAbierta = false;
      modoManualSalida = false;

      vehiculoVistoSalida = false;

      Serial.println("[WEB] Salida cerrada.");

    }

    return true;
  }

  Serial.print("[HTTP] Error: ");
  Serial.println(codigo);

  return false;
}

// ======================================================
// MEDIR DISTANCIA CON HC-SR04
// ======================================================

float medirDistancia(int pinTrig, int pinEcho) {

  digitalWrite(pinTrig, LOW);
  delayMicroseconds(2);

  digitalWrite(pinTrig, HIGH);
  delayMicroseconds(10);

  digitalWrite(pinTrig, LOW);

  unsigned long duracion = pulseIn(
    pinEcho,
    HIGH,
    TIEMPO_MAXIMO_ECO
  );

  if (duracion == 0) {
    return -1;
  }

  float distancia =
    duracion * 0.0343 / 2.0;

  return distancia;
}

// ======================================================
// OBTENER PROMEDIO DE DISTANCIAS
// ======================================================

float obtenerDistanciaPromedio(
  int pinTrig,
  int pinEcho
) {

  const int CANTIDAD_LECTURAS = 3;

  float suma = 0;
  int lecturasValidas = 0;

  for (
    int lectura = 0;
    lectura < CANTIDAD_LECTURAS;
    lectura++
  ) {

    float distancia = medirDistancia(
      pinTrig,
      pinEcho
    );

    if (distancia >= DISTANCIA_MINIMA_CM) {

      suma += distancia;
      lecturasValidas++;

    }

    delay(60);
  }

  if (lecturasValidas == 0) {
    return -1;
  }

  return suma / lecturasValidas;
}

// ======================================================
// DETECTAR VEHICULO EN UNA PLAZA
// ======================================================

bool detectarVehiculo(float distancia) {

  if (distancia < 0) {
    return false;
  }

  if (
    distancia >= DISTANCIA_MINIMA_CM &&
    distancia <= DISTANCIA_OCUPADA_CM
  ) {

    return true;

  }

  return false;
}

// ======================================================
// CONTAR PLAZAS LIBRES
// ======================================================

int contarLibres() {

  int libres = 0;

  for (
    int plaza = 0;
    plaza < CANTIDAD_PLAZAS;
    plaza++
  ) {

    if (!plazasOcupadas[plaza]) {
      libres++;
    }
  }

  return libres;
}

// ======================================================
// CONTROL DE LED
// ======================================================

void actualizarLeds(
  int numeroPlaza,
  bool ocupada
) {

  if (ocupada) {

    digitalWrite(
      pinesLedVerde[numeroPlaza],
      LOW
    );

    digitalWrite(
      pinesLedRojo[numeroPlaza],
      HIGH
    );

  } else {

    digitalWrite(
      pinesLedVerde[numeroPlaza],
      HIGH
    );

    digitalWrite(
      pinesLedRojo[numeroPlaza],
      LOW
    );

  }
}

// ======================================================
// DETECTAR VEHICULO FRENTE A LAS BARRERAS
// ======================================================

bool detectarVehiculoBarrera(float distancia) {

  return (
    distancia >= DISTANCIA_MINIMA_CM &&
    distancia <= DISTANCIA_BARRERA_CM
  );
}

// ======================================================
// GESTIONAR BARRERA DE ENTRADA
// ======================================================

void gestionarEntrada() {

  distanciaEntrada = medirDistancia(
    PIN_TRIG_BARRERAS,
    PIN_ECHO_ENTRADA
  );

  bool hayVehiculo =
    detectarVehiculoBarrera(distanciaEntrada);

  if (
    entradaAbierta &&
    modoManualEntrada
  ) {
    return;
  }

  if (entradaAbierta) {

    if (hayVehiculo) {

      vehiculoVistoEntrada = true;
      ultimoVehiculoEntrada = millis();

    } else {

      bool pasoCompleto =
        vehiculoVistoEntrada &&
        (
          millis() - ultimoVehiculoEntrada >=
          TIEMPO_CIERRE_MS
        );

      bool tiempoAgotadoSinVehiculo =
        !vehiculoVistoEntrada &&
        (
          millis() - tiempoAperturaEntrada >=
          TIEMPO_MAX_ESPERA_MS
        );

      if (
        pasoCompleto ||
        tiempoAgotadoSinVehiculo
      ) {

        objetivoEntrada = ANGULO_CERRADA;
        entradaAbierta = false;

        vehiculoVistoEntrada = false;
        deteccionesEntrada = 0;

        Serial.println(
          "ENTRADA: BARRERA CERRADA"
        );

      }
    }
  }
}

// ======================================================
// GESTIONAR BARRERA DE SALIDA
// ======================================================

void gestionarSalida() {

  distanciaSalida = medirDistancia(
    PIN_TRIG_BARRERAS,
    PIN_ECHO_SALIDA
  );

  bool hayVehiculo =
    detectarVehiculoBarrera(distanciaSalida);

  if (
    salidaAbierta &&
    modoManualSalida
  ) {
    return;
  }

  if (salidaAbierta) {

    if (hayVehiculo) {

      vehiculoVistoSalida = true;
      ultimoVehiculoSalida = millis();

    } else {

      bool pasoCompleto =
        vehiculoVistoSalida &&
        (
          millis() - ultimoVehiculoSalida >=
          TIEMPO_CIERRE_MS
        );

      bool tiempoAgotadoSinVehiculo =
        !vehiculoVistoSalida &&
        (
          millis() - tiempoAperturaSalida >=
          TIEMPO_MAX_ESPERA_MS
        );

      if (
        pasoCompleto ||
        tiempoAgotadoSinVehiculo
      ) {

        objetivoSalida = ANGULO_CERRADA;
        salidaAbierta = false;

        vehiculoVistoSalida = false;
        deteccionesSalida = 0;

        Serial.println(
          "SALIDA: BARRERA CERRADA"
        );

      }
    }
  }
}

// ======================================================
// ALERTA DE CONTRAMANO
// HC-SR04 + BUZZER
// ======================================================

void gestionarContramano() {

  // Medir distancia del sensor de contramano

  distanciaContramano = medirDistancia(
    PIN_TRIG_CONTRAMANO,
    PIN_ECHO_CONTRAMANO
  );

  // Detectar cualquier objeto a 10 cm o menos

  bool detectaObjeto =
    distanciaContramano >= DISTANCIA_MINIMA_CM &&
    distanciaContramano <= DISTANCIA_CONTRAMANO_CM;

  // Activar el buzzer mientras detecte el objeto

  alarmaActiva = detectaObjeto;

  if (detectaObjeto) {

    Serial.print("OBJETO DETECTADO: ");

    Serial.print(distanciaContramano, 1);

    Serial.println(" cm - BUZZER ACTIVADO");

  }
}

// ======================================================
// GESTIONAR BARRERAS
// ======================================================

void gestionarBarreras() {

  if (!BARRERAS_ACTIVAS) {
    return;
  }

  gestionarEntrada();

  delay(30);

  gestionarSalida();
}

// ======================================================
// ACTUALIZAR PANTALLA LCD
// ======================================================

void actualizarPantalla(
  int plazasLibres,
  int plazasOcupadasCantidad
) {

  lcd.setCursor(0, 0);

  lcd.print("Libres: ");
  lcd.print(plazasLibres);
  lcd.print(" de 4  ");

  lcd.setCursor(0, 1);

  lcd.print("Ocupadas: ");
  lcd.print(plazasOcupadasCantidad);
  lcd.print("   ");
}

// ======================================================
// MONITOR SERIAL
// ======================================================

void mostrarMonitorSerial(
  int plazasLibres,
  int plazasOcupadasCantidad
) {

  Serial.println();
  Serial.println("================================");
  Serial.println(" ESTADO ACTUAL DEL PARQUEADERO");
  Serial.println("================================");

  for (
    int plaza = 0;
    plaza < CANTIDAD_PLAZAS;
    plaza++
  ) {

    Serial.print("Plaza ");
    Serial.print(plaza + 1);
    Serial.print(": ");

    if (distancias[plaza] < 0) {

      Serial.print("Sin lectura");

    } else {

      Serial.print(distancias[plaza], 1);
      Serial.print(" cm");

    }

    Serial.print(" - ");

    if (plazasOcupadas[plaza]) {

      Serial.println("OCUPADA");

    } else {

      Serial.println("LIBRE");

    }
  }

  Serial.println("--------------------------------");

  Serial.print("Plazas libres: ");
  Serial.println(plazasLibres);

  Serial.print("Plazas ocupadas: ");
  Serial.println(plazasOcupadasCantidad);

  if (BARRERAS_ACTIVAS) {

    Serial.println("--------------------------------");

    Serial.print("Entrada: ");

    if (distanciaEntrada < 0) {

      Serial.print("Sin lectura");

    } else {

      Serial.print(distanciaEntrada, 1);
      Serial.print(" cm");

    }

    Serial.print(" - Barrera ");

    Serial.println(
      entradaAbierta ? "ABIERTA" : "CERRADA"
    );

    Serial.print("Salida: ");

    if (distanciaSalida < 0) {

      Serial.print("Sin lectura");

    } else {

      Serial.print(distanciaSalida, 1);
      Serial.print(" cm");

    }

    Serial.print(" - Barrera ");

    Serial.println(
      salidaAbierta ? "ABIERTA" : "CERRADA"
    );
  }

  Serial.println("--------------------------------");

  Serial.print("Sensor contramano: ");

  if (distanciaContramano < 0) {

    Serial.println("Sin lectura");

  } else {

    Serial.print(distanciaContramano, 1);
    Serial.println(" cm");

  }

  Serial.print("Alarma: ");

  Serial.println(
    alarmaActiva ? "ACTIVADA" : "DESACTIVADA"
  );
}

// ======================================================
// CONFIGURACION INICIAL
// ======================================================

void setup() {

  Serial.begin(115200);

  // Inicializar pantalla LCD

  Wire.begin(PIN_SDA, PIN_SCL);

  lcd.init();
  lcd.backlight();
  lcd.clear();

  lcd.setCursor(0, 0);
  lcd.print("PARQUEADERO");

  lcd.setCursor(0, 1);
  lcd.print("INTELIGENTE");

  // Configurar sensores y LED de las plazas

  for (
    int plaza = 0;
    plaza < CANTIDAD_PLAZAS;
    plaza++
  ) {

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

  // Configurar sensores de las barreras

  pinMode(PIN_TRIG_BARRERAS, OUTPUT);

  pinMode(PIN_ECHO_ENTRADA, INPUT);

  pinMode(PIN_ECHO_SALIDA, INPUT);

  digitalWrite(PIN_TRIG_BARRERAS, LOW);

  // Configurar HC-SR04 de contramano

  pinMode(PIN_TRIG_CONTRAMANO, OUTPUT);

  pinMode(PIN_ECHO_CONTRAMANO, INPUT);

  digitalWrite(PIN_TRIG_CONTRAMANO, LOW);

  // Configurar buzzer

  pinMode(PIN_BUZZER, OUTPUT);

  digitalWrite(PIN_BUZZER, LOW);

  // Configurar servomotores

  ESP32PWM::allocateTimer(0);
  ESP32PWM::allocateTimer(1);

  servoEntrada.setPeriodHertz(50);
  servoSalida.setPeriodHertz(50);

  servoEntrada.attach(
    PIN_SERVO_ENTRADA,
    500,
    2400
  );

  servoSalida.attach(
    PIN_SERVO_SALIDA,
    500,
    2400
  );

  servoEntrada.write(ANGULO_CERRADA);
  servoSalida.write(ANGULO_CERRADA);

  // Crear tarea de servomotores y buzzer

  xTaskCreate(
    tareaServos,
    "servos",
    3072,
    NULL,
    1,
    NULL
  );

  // Conectar WiFi solamente si esta habilitado

  if (USAR_WIFI) {

    iniciarWiFi();

  } else {

    Serial.println("WiFi desactivado.");
    Serial.println("Funcionamiento en modo local.");

  }

  delay(2000);

  lcd.clear();

  Serial.println();
  Serial.println("================================");
  Serial.println(" SMART PARKING INICIADO");
  Serial.println("================================");
}

// ======================================================
// PROGRAMA PRINCIPAL
// ======================================================

void loop() {

  int cantidadOcupadas = 0;

  // Leer las cuatro plazas

  for (
    int plaza = 0;
    plaza < CANTIDAD_PLAZAS;
    plaza++
  ) {

    // Revisar barreras

    gestionarBarreras();

    // Obtener distancia promedio

    distancias[plaza] = obtenerDistanciaPromedio(
      pinesTrig[plaza],
      pinesEcho[plaza]
    );

    // Determinar si esta ocupada

    plazasOcupadas[plaza] = detectarVehiculo(
      distancias[plaza]
    );

    // Actualizar LED

    actualizarLeds(
      plaza,
      plazasOcupadas[plaza]
    );

    if (plazasOcupadas[plaza]) {

      cantidadOcupadas++;

    }
  }

  // Calcular plazas libres

  int cantidadLibres =
    CANTIDAD_PLAZAS - cantidadOcupadas;

  // Actualizar LCD

  actualizarPantalla(
    cantidadLibres,
    cantidadOcupadas
  );

  // Mostrar informacion

  mostrarMonitorSerial(
    cantidadLibres,
    cantidadOcupadas
  );

  // Gestionar sensores de las barreras

  gestionarBarreras();

  // Gestionar HC-SR04 de contramano
  // Esta funcion trabaja independientemente
  // del estado de las barreras.

  gestionarContramano();

  // Gestionar conexion web si esta habilitada

  if (USAR_WIFI) {

    revisarWiFi();

    if (
      millis() - ultimoEnvio >= esperaEnvioMs
    ) {

      ultimoEnvio = millis();

      if (enviarEstadoWeb()) {

        esperaEnvioMs = INTERVALO_ENVIO_MS;

      } else {

        esperaEnvioMs = ESPERA_TRAS_FALLO_MS;

      }
    }
  }

  delay(300);
}
