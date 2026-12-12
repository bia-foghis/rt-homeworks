// Device-ul IoT din tema 01, de data aceasta pe un ESP32-C3 Super Mini.
//
// Aceeași logică și același protocol ca device-simulator din tema 01, cu trei
// taskuri FreeRTOS în loc de trei thread-uri Java:
//
//   task periodic --(coada de alarme)--> task sporadic
//        |                                     |
//        +---- telemetry ---> MQTT <--- alarm -+
//                              |
//                          commands --> command_received() --(coada de comenzi)--> task aperiodic ---> status
//
// Gata implementate (nu trebuie modificate):
//   config.h         setările: Wi-Fi, broker, STUDENT, valorile inițiale; DEVICE_ID
//                    se citește din adresa MAC a plăcii
//   connection.h/cpp Wi-Fi, ora exactă (SNTP), clientul MQTT, mqtt_publish(), epoch_ms()
//
// Așa cum este, schița se conectează la Wi-Fi și la broker și afișează pe
// Serial comenzile primite. Taskurile le scrieți voi: TODO 0 ... TODO 3.
// Exemplele de pornire sunt în laboratorul 0 din rt-labs-esp32c3; vezi
// exemple/README.md din folderul temei.
//
// Placa: ESP32C3 Dev Module, USB CDC On Boot: Enabled. Serial Monitor: 115200 baud.

#include "config.h"
#include "connection.h"

// Temperatura cipului, în °C, de la senzorul intern al ESP32-C3.
// Este temperatura siliciului, nu a camerei: imediat după pornirea Wi-Fi-ului
// poate fi în jur de 50 °C, apoi scade în câteva minute spre 35-40 °C.
// Rezoluția este de aproximativ 1 °C. Ca să provocați alarme, puneți pragul
// cu SET_THRESHOLD cu un grad sub valoarea citită.
float read_temperature(void) {
    return temperatureRead();
}

// Perioada si pragul: citite de taskul periodic, modificate de taskul aperiodic
volatile uint32_t period_ms = PERIOD_MS_INITIAL;
volatile float threshold = THRESHOLD_INITIAL;

// Elementul cozii de alarme: temperatura care a depasit pragul si pragul de atunci
struct AlarmEvent {
    float temperature;
    float threshold;
};

// Elementul cozii de comenzi: textul comenzii, copiat in intregime
struct Command {
    char text[COMMAND_MAX_LEN];
};

// Cozile (create în setup(), TODO 0 a)
QueueHandle_t alarm_queue;
QueueHandle_t command_queue;

// TODO 1: TASK PERIODIC, cu perioada T (inițial PERIOD_MS_INITIAL).
//   Fiecare job:
//   - citește temperatura: read_temperature()
//   - publică telemetria: mqtt_publish("telemetry", "deviceId;timestamp;temperatura")
//     (timestamp = epoch_ms(), tipărit cu %lld; temperatura cu "%.2f")
//   - dacă temperatura depășește pragul (inițial THRESHOLD_INITIAL), pune
//     un eveniment în coada de alarme, fără să se blocheze (timeout 0).
//     Taskul periodic NU tratează alarma: o tratează taskul sporadic.
//   Eliberările respectă grila r_k = r_0 + kT: folosiți așteptare absolută
//   (xTaskDelayUntil), nu relativă (delay, vTaskDelay), ca să nu apară derivă.
//   Perioada și pragul se schimbă prin comenzi (taskul aperiodic), deci sunt
//   variabile globale volatile, citite la fiecare job.

void periodic_task(void* param) {
    TickType_t last = xTaskGetTickCount();     // r_0: momentul primei eliberări
    char msg[96];

    for (;;) {
        // jobul: citeste senzorul si publica telemetria
        float t = read_temperature();
        snprintf(msg, sizeof(msg), "%s;%lld;%.2f", DEVICE_ID, (long long)epoch_ms(), t);
        mqtt_publish("telemetry", msg);
        Serial.printf("[periodic] %s  (T = %lu ms)\n", msg, (unsigned long)period_ms);

        // prea cald -> semnaleaza alarma, fara sa se blocheze (timeout 0)
        float thr = threshold;
        if (t > thr) {
            AlarmEvent ev = { t, thr };
            if (xQueueSend(alarm_queue, &ev, 0) != pdTRUE) {
                Serial.println("[periodic] coada de alarme e plina, eveniment pierdut");
            }
        }

        // asteptare absoluta pana la urmatoarea eliberare: r_{k+1} = r_k + T
        xTaskDelayUntil(&last, pdMS_TO_TICKS(period_ms));
    }
}

// TODO 2: TASK SPORADIC, tratează alarmele de temperatură.
//   - așteaptă un eveniment din coada de alarme
//   - dacă de la ultima alarmă publicată au trecut mai puțin de
//     MIN_INTERARRIVAL_MS, respinge evenimentul (afișați un mesaj pe Serial)
//   - altfel publică: mqtt_publish("alarm", "deviceId;timestamp;temperatura;prag")
//   Pentru intervale folosiți un timp monoton, millis(), nu epoch_ms().

void sporadic_task(void* param) {
    AlarmEvent ev;
    uint32_t last_release = 0;     // momentul ultimei alarme publicate (millis)
    bool first = true;             // prima alarma e acceptată mereu
    char msg[96];

    for (;;) {
        // asteapta (blocat, fara sa consume procesor) urmatorul eveniment
        if (xQueueReceive(alarm_queue, &ev, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        uint32_t now = millis();

        // impune intervalul minim intre sosiri
        if (!first && now - last_release < MIN_INTERARRIVAL_MS) {
            Serial.printf("[sporadic] RESPINS %.2f: au trecut doar %lu ms (minim %lu ms)\n",
                          ev.temperature, (unsigned long)(now - last_release),
                          (unsigned long)MIN_INTERARRIVAL_MS);
            continue;
        }
        first = false;
        last_release = now;

        // publica alarma: deviceId;timestamp;temperatura;prag
        snprintf(msg, sizeof(msg), "%s;%lld;%.2f;%.2f",
                 DEVICE_ID, (long long)epoch_ms(), ev.temperature, ev.threshold);
        mqtt_publish("alarm", msg);
        Serial.printf("[sporadic] ALARMA publicata: %s\n", msg);
    }
}

// TODO 3: TASK APERIODIC, execută comenzile primite de la business service.
//   Comenzile ajung în command_received() (mai jos), care le pune în coada de
//   comenzi; fiecare comandă eliberează un job al taskului:
//     SET_INTERVAL <ms>       schimbă perioada T a taskului periodic
//     SET_THRESHOLD <valoare> schimbă pragul de alarmă
//     RESET                   readuce perioada și pragul la valorile inițiale
//     STATUS                  raportează perioada și pragul curente
//   După fiecare comandă publică o confirmare:
//     mqtt_publish("status", "deviceId;timestamp;OK SET_INTERVAL 1000")
//   O comandă necunoscută sau un parametru invalid nu oprește taskul: se
//   publică "ERROR <motiv>".

// Executa o comanda si scrie in reply raspunsul: "OK ..." sau "ERROR ...".
void execute_command(char* cmd, char* reply, size_t size) {
    char* name = strtok(cmd, " \t\r\n");     // primul cuvant: numele comenzii
    char* arg  = strtok(NULL, " \t\r\n");    // al doilea cuvant: parametrul (poate lipsi)
    char* end;

    if (name == NULL) {
        snprintf(reply, size, "ERROR comanda goala");
    } else if (strcasecmp(name, "SET_INTERVAL") == 0) {
        long ms = (arg != NULL) ? strtol(arg, &end, 10) : 0;
        if (arg == NULL || *end != '\0' || ms <= 0) {
            snprintf(reply, size, "ERROR interval invalid: %s", arg ? arg : "(lipsa)");
        } else {
            period_ms = (uint32_t)ms;
            snprintf(reply, size, "OK SET_INTERVAL %ld", ms);
        }
    } else if (strcasecmp(name, "SET_THRESHOLD") == 0) {
        float value = (arg != NULL) ? strtof(arg, &end) : 0;
        if (arg == NULL || *end != '\0') {
            snprintf(reply, size, "ERROR prag invalid: %s", arg ? arg : "(lipsa)");
        } else {
            threshold = value;
            snprintf(reply, size, "OK SET_THRESHOLD %.2f", value);
        }
    } else if (strcasecmp(name, "RESET") == 0) {
        period_ms = PERIOD_MS_INITIAL;
        threshold = THRESHOLD_INITIAL;
        snprintf(reply, size, "OK RESET");
    } else if (strcasecmp(name, "STATUS") == 0) {
        snprintf(reply, size, "OK STATUS interval=%lu threshold=%.2f",
                 (unsigned long)period_ms, (float)threshold);
    } else {
        snprintf(reply, size, "ERROR comanda necunoscuta: %s", name);
    }
}

void aperiodic_task(void* param) {
    Command cmd;
    char reply[96];
    char msg[128];

    for (;;) {
        // asteapta (blocat) urmatoarea comanda
        if (xQueueReceive(command_queue, &cmd, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        Serial.printf("[aperiodic] execut: %s\n", cmd.text);

        execute_command(cmd.text, reply, sizeof(reply));

        // confirmarea: deviceId;timestamp;OK ... / ERROR ...
        snprintf(msg, sizeof(msg), "%s;%lld;%s", DEVICE_ID, (long long)epoch_ms(), reply);
        mqtt_publish("status", msg);
        Serial.printf("[aperiodic] -> %s\n", reply);
    }
}

// Apelata de clientul MQTT pentru fiecare comanda primita (vezi connection.h).
void command_received(const char* text) {
    Serial.printf("[mqtt] comandă primită: %s\n", text);
    // TODO 3: puneți comanda în coada de comenzi, fără să vă blocați
    //   (timeout 0). text este valid doar în timpul acestui apel: elementul
    //   cozii trebuie să conțină textul însuși (de exemplu un struct cu
    //   char text[COMMAND_MAX_LEN]), nu un pointer.

    Command cmd;
    snprintf(cmd.text, sizeof(cmd.text), "%s", text);    // copiaza textul in element
    if (xQueueSend(command_queue, &cmd, 0) != pdTRUE) {
        Serial.println("[mqtt] coada de comenzi e plina, comanda pierduta");
    }
}

void setup() {
    Serial.begin(115200);
    // Fără așteptare la scriere: cu placa la USB, dar fără Serial Monitor deschis,
    // fiecare Serial.printf() ar aștepta până la 2 s să fie citit și ar întârzia
    // taskul care scrie. Așa, textul pe care nu-l citește nimeni se pierde.
    Serial.setTxTimeoutMs(0);
    uint32_t t = millis();
    while (!Serial && millis() - t < 3000) delay(10);  // așteptăm Serial Monitor, cel mult 3 s
    delay(200);
    Serial.println();
    Serial.printf("=== tema 02: STUDENT %s, DEVICE_ID %s ===\n", STUDENT, DEVICE_ID);

    wifi_connect();
    time_sync();

    // TODO 0 (a): creați cele două cozi (xQueueCreate): coada de alarme și
    //   coada de comenzi. Înainte de mqtt_start(): de acolo încolo pot sosi
    //   comenzi, iar command_received() le pune în coada de comenzi.

    alarm_queue = xQueueCreate(10, sizeof(AlarmEvent));
    command_queue = xQueueCreate(10, sizeof(Command));
    if (alarm_queue == NULL || command_queue == NULL) {
        Serial.println("EROARE: nu s-au putut crea cozile (memorie insuficientă)");
        for (;;) delay(1000);   // ne oprim aici: fără cozi, aplicația nu poate funcționa
    }

    mqtt_start();

    // TODO 0 (b): porniți cele trei taskuri (xTaskCreate). După mqtt_start(),
    //   ca primele mesaje publicate să nu se piardă. Alegeți prioritățile
    //   între 2 și 19: peste loopTask (1), sub taskurile sistemului pentru
    //   evenimente și Wi-Fi (20, 23). Stiva, în octeți: cel puțin 4096.

    if (xTaskCreate(periodic_task,  "periodic",  4096, NULL, 4, NULL) != pdPASS ||
      xTaskCreate(sporadic_task,  "sporadic",  4096, NULL, 3, NULL) != pdPASS ||
      xTaskCreate(aperiodic_task, "aperiodic", 4096, NULL, 2, NULL) != pdPASS) {
      Serial.println("EROARE: nu s-au putut porni toate taskurile");
    }
}

void loop() {
    // Totul se face în taskuri: loop() nu are nimic de făcut.
    delay(1000);
}
 