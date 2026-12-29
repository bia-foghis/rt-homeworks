// Semafor pentru pietoni, cu buton, pe ESP32-C3 Super Mini.
//
// Placa este controlerul semaforului; lămpile sunt desenate de dashboard, care
// le aprinde după mesajele "lights" publicate de placă. Patru activități:
//
//   ISR buton BOOT ----+
//                      +--(coada butonului)--> task sporadic
//   command_received --+   (BUTTON)                 |
//                                                   v
//                                         [ starea semaforului ] <-- mutex
//                                            ^          |
//                                            |          v
//                         task periodic de control   task periodic de ieșire
//                         (fazele, T = 100 ms)       (lămpile, T = 500 ms) --> lights
//
// Gata implementate (nu trebuie modificate):
//   config.h         setările: Wi-Fi, broker, STUDENT, pinii, perioadele, duratele fazelor
//   connection.h/cpp Wi-Fi, ora exactă (SNTP), clientul MQTT, mqtt_publish(), epoch_ms()
//
// Așa cum este, schița se conectează la Wi-Fi și la broker și afișează pe
// Serial comenzile primite. Restul îl scrieți voi: TODO 0 ... TODO 3.
//
// Placa: ESP32C3 Dev Module, USB CDC On Boot: Enabled. Serial Monitor: 115200 baud.

#include "config.h"
#include "connection.h"

// Fazele semaforului (vezi tabelul și diagrama din README.md). Numele din
// PHASE_NAMES sunt cele din mesajul "lights", în aceeași ordine ca în enum.
enum Phase { CAR_GREEN, CAR_YELLOW, ALL_RED, PED_GREEN };
const char* const PHASE_NAMES[] = {"CAR_GREEN", "CAR_YELLOW", "ALL_RED", "PED_GREEN"};

// Culorile unei lămpi, cu numele din mesajul "lights".
enum Light { RED, YELLOW, GREEN };
const char* const LIGHT_NAMES[] = {"RED", "YELLOW", "GREEN"};

// TODO 0 (c): STAREA SEMAFORULUI, partajată de taskuri și protejată de un
//   mutex (xSemaphoreCreateMutex). De exemplu un struct cu:
//   - faza curentă
//   - momentul intrării în faza curentă (millis()), din care se calculează
//     cât a durat faza și cât mai are
//   - cererea pietonului (lampa AȘTEPTAȚI): setată de taskul sporadic,
//     ștearsă de taskul de control la intrarea în PED_GREEN
//   Mutexul se ține cât mai puțin: în el doar citiți sau scrieți câmpurile
//   (eventual copiați starea într-o variabilă locală). Fără mqtt_publish(),
//   Serial sau așteptări cât timp țineți mutexul.

struct TrafficState {
    Phase phase;               // faza curentă
    uint32_t phase_start_ms;   // millis() la intrarea în faza curentă
    bool request;              // cererea pietonului (lampa AȘTEPTAȚI)
};

TrafficState g_state = { CAR_GREEN, 0, false };
SemaphoreHandle_t g_state_mutex;

struct Press {
    uint32_t at_ms;            // momentul apăsării, pus de cine trimite (ISR sau command_received)
};

QueueHandle_t g_button_queue;

// TODO 1: TASK PERIODIC DE CONTROL, cu perioada CONTROL_PERIOD_MS.
//   La fiecare job, cu mutexul luat, decide dacă faza curentă s-a terminat și
//   trece în faza următoare, după tabelul din README.md:
//     CAR_GREEN  -> CAR_YELLOW  după CAR_GREEN_MIN_MS, doar dacă există o cerere
//     CAR_YELLOW -> ALL_RED     după CAR_YELLOW_MS
//     ALL_RED    -> PED_GREEN   după ALL_RED_MS; aici se șterge cererea pietonului
//     PED_GREEN  -> CAR_GREEN   după PED_GREEN_MS
//   La fiecare schimbare de fază notați momentul intrării în faza nouă.
//   Taskul nu publică nimic: doar actualizează starea. După ce eliberează
//   mutexul, afișează pe Serial faza nouă, dacă s-a schimbat.
//   Eliberările respectă grila r_k = r_0 + kT: așteptare absolută (xTaskDelayUntil).
//   Durata unei faze se măsoară cu un timp monoton (millis()), nu cu epoch_ms().

void control_task(void* param) {
    TickType_t last = xTaskGetTickCount();

    for (;;) {
        uint32_t now = millis();

        xSemaphoreTake(g_state_mutex, portMAX_DELAY);
        Phase before = g_state.phase;
        uint32_t elapsed = now - g_state.phase_start_ms;
        Phase next = before;

        switch (before) {
            case CAR_GREEN:
                if (elapsed >= CAR_GREEN_MIN_MS && g_state.request) next = CAR_YELLOW;
                break;
            case CAR_YELLOW:
                if (elapsed >= CAR_YELLOW_MS) next = ALL_RED;
                break;
            case ALL_RED:
                if (elapsed >= ALL_RED_MS) next = PED_GREEN;
                break;
            case PED_GREEN:
                if (elapsed >= PED_GREEN_MS) next = CAR_GREEN;
                break;
        }

        if (next != before) {
            g_state.phase = next;
            g_state.phase_start_ms = now;
            if (next == PED_GREEN) g_state.request = false;
        }
        xSemaphoreGive(g_state_mutex);

        if (next != before) {
            Serial.printf("[control] %s -> %s\n", PHASE_NAMES[before], PHASE_NAMES[next]);
        }

        xTaskDelayUntil(&last, pdMS_TO_TICKS(CONTROL_PERIOD_MS));
    }
}

// TODO 2: TASK PERIODIC DE IEȘIRE, cu perioada OUTPUT_PERIOD_MS.
//   La fiecare job:
//   - copiază starea (cu mutexul luat, cât mai scurt)
//   - stabilește culorile celor două lămpi din faza curentă (tabelul din README.md)
//   - calculează secundele rămase din verdele pietonilor: în PED_GREEN,
//     rotunjite în sus (7,2 s rămase -> 8); 0 în celelalte faze
//   - publică: mqtt_publish("lights", "deviceId;timestamp;faza;masini;pietoni;asteptati;secunde")
//     de exemplu "esp32-a1b2c3;1727600000000;PED_GREEN;RED;GREEN;0;8"
//   - aprinde LED-ul de pe placă (LED_PIN, aprins pe LOW) cât timp lampa
//     AȘTEPTAȚI este aprinsă
//   Așteptare absolută (xTaskDelayUntil), ca și la taskul de control.

void output_task(void* param) {
    TickType_t last = xTaskGetTickCount();
    char msg[128];

    for (;;) {
        // copia stării, cu mutexul ținut cât mai puțin
        xSemaphoreTake(g_state_mutex, portMAX_DELAY);
        TrafficState s = g_state;
        xSemaphoreGive(g_state_mutex);
        uint32_t now = millis();

        // culorile lămpilor, din faza curentă
        Light cars, peds;
        switch (s.phase) {
            case CAR_GREEN:  cars = GREEN;  peds = RED;   break;
            case CAR_YELLOW: cars = YELLOW; peds = RED;   break;
            case ALL_RED:    cars = RED;    peds = RED;   break;
            case PED_GREEN:  cars = RED;    peds = GREEN; break;
            default:         cars = RED;    peds = RED;   break;
        }

        // secundele rămase pentru pietoni, rotunjite în sus; 0 în celelalte faze
        uint32_t seconds = 0;
        if (s.phase == PED_GREEN) {
            uint32_t elapsed = now - s.phase_start_ms;
            if (elapsed < PED_GREEN_MS) {
                seconds = (PED_GREEN_MS - elapsed + 999) / 1000;
            }
        }

        // mesajul lights: deviceId;timestamp;faza;masini;pietoni;asteptati;secunde
        snprintf(msg, sizeof(msg), "%s;%lld;%s;%s;%s;%d;%lu",
                 DEVICE_ID, (long long)epoch_ms(), PHASE_NAMES[s.phase],
                 LIGHT_NAMES[cars], LIGHT_NAMES[peds],
                 s.request ? 1 : 0, (unsigned long)seconds);
        mqtt_publish("lights", msg);

        // LED-ul plăcii: aprins (LOW) cât timp lampa AȘTEPTAȚI e aprinsă
        digitalWrite(LED_PIN, s.request ? LOW : HIGH);

        xTaskDelayUntil(&last, pdMS_TO_TICKS(OUTPUT_PERIOD_MS));
    }
}

// TODO 3: TASK SPORADIC, tratează apăsările butonului pentru pietoni.
//   Apăsările vin din două surse, în aceeași coadă (coada butonului):
//   - butonul BOOT de pe placă, printr-o rutină de întrerupere (ISR, mai jos)
//   - butonul virtual din dashboard: comanda "BUTTON", pusă în coadă de
//     command_received()
//   Taskul:
//   - așteaptă o apăsare din coada butonului
//   - dacă de la ultima apăsare acceptată au trecut mai puțin de
//     MIN_INTERARRIVAL_MS, o respinge (mesaj pe Serial). Așa se filtrează și
//     contactele imperfecte ale butonului (bounce), care produc mai multe
//     întreruperi la o singură apăsare.
//   - altfel înregistrează cererea pietonului în starea semaforului (cu mutexul)
//     și afișează pe Serial că a acceptat-o
//   Momentul sosirii se ia când apăsarea intră în coadă (în ISR sau în
//   command_received()), nu când o preia taskul, și se pune în elementul cozii.

void button_task(void* param) {
    Press p;
    uint32_t last_accepted_ms = 0;
    bool first = true;

    for (;;) {
        // așteaptă (blocat) următoarea apăsare
        if (xQueueReceive(g_button_queue, &p, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        // intervalul minim între sosiri: respinge apăsările prea dese (și bounce-ul)
        if (!first && p.at_ms - last_accepted_ms < MIN_INTERARRIVAL_MS) {
            Serial.printf("[sporadic] t = %lu ms  RESPINS: doar %lu ms de la ultima acceptata (minim %lu ms)\n",
                          (unsigned long)p.at_ms, (unsigned long)(p.at_ms - last_accepted_ms),
                          (unsigned long)MIN_INTERARRIVAL_MS);
            continue;
        }
        first = false;
        last_accepted_ms = p.at_ms;

        // înregistrează cererea pietonului, cu mutexul
        xSemaphoreTake(g_state_mutex, portMAX_DELAY);
        g_state.request = true;
        xSemaphoreGive(g_state_mutex);

        Serial.printf("[sporadic] t = %lu ms  ACCEPTAT: cererea pietonului inregistrata\n",
                      (unsigned long)p.at_ms);
    }
}

// TODO 3: RUTINA DE ÎNTRERUPERE a butonului BOOT, înregistrată în setup() cu
//   attachInterrupt(digitalPinToInterrupt(BUTTON_PIN), button_isr, FALLING).
//   Scurtă: pune o apăsare în coada butonului cu xQueueSendFromISR() și atât.
//   Fără Serial, fără mqtt_publish(), fără mutex. Se declară cu IRAM_ATTR:
//
//   void IRAM_ATTR button_isr(void) { ... }

void IRAM_ATTR button_isr(void) {
    Press p = { (uint32_t)(xTaskGetTickCountFromISR() * portTICK_PERIOD_MS) };
    BaseType_t woken = pdFALSE;
    xQueueSendFromISR(g_button_queue, &p, &woken);
    portYIELD_FROM_ISR(woken);
}

// Apelată de clientul MQTT pentru fiecare comandă primită (vezi connection.h).
void command_received(const char* text) {
    Serial.printf("[mqtt] comandă primită: %s\n", text);
    // TODO 3: "BUTTON" merge în coada butonului (o apăsare, la fel ca cea din
    //   ISR), fără să vă blocați (timeout 0). Celelalte comenzi se ignoră:
    //   în această temă placa nu are alte comenzi.
    if (strcmp(text, "BUTTON") == 0) {
        Press p = { (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS) };
        if (xQueueSend(g_button_queue, &p, 0) != pdTRUE) {
            Serial.println("[mqtt] coada butonului e plina, apasare pierduta");
        }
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
    Serial.printf("=== tema 03: STUDENT %s, DEVICE_ID %s ===\n", STUDENT, DEVICE_ID);

    pinMode(LED_PIN, OUTPUT);
    digitalWrite(LED_PIN, HIGH);  // LED stins
    pinMode(BUTTON_PIN, INPUT_PULLUP);

    wifi_connect();
    time_sync();

    // TODO 0 (a): creați mutexul stării (xSemaphoreCreateMutex) și coada
    //   butonului (xQueueCreate). Înainte de mqtt_start(): de acolo încolo pot
    //   sosi comenzi, iar command_received() pune "BUTTON" în coadă.
    //   Notați și momentul intrării în faza inițială (CAR_GREEN).

    g_state_mutex = xSemaphoreCreateMutex();
    g_button_queue = xQueueCreate(10, sizeof(Press));
    if (g_state_mutex == NULL || g_button_queue == NULL) {
        Serial.println("EROARE: nu s-au putut crea mutexul sau coada");
        for (;;) delay(1000);
    }

    g_state.phase = CAR_GREEN;
    g_state.phase_start_ms = millis();
    g_state.request = false;

    mqtt_start();

    // TODO 0 (b): porniți cele trei taskuri (xTaskCreate), apoi înregistrați
    //   întreruperea butonului (attachInterrupt). Alegeți prioritățile între
    //   2 și 19 (peste loopTask, sub taskurile sistemului); pentru cele două
    //   taskuri periodice, după regula Rate Monotonic. Stiva, în octeți: cel puțin 4096.
    if (xTaskCreate(control_task, "control", 4096, NULL, 4, NULL) != pdPASS ||
        xTaskCreate(output_task,  "output",  4096, NULL, 3, NULL) != pdPASS ||
        xTaskCreate(button_task,  "button",  4096, NULL, 2, NULL) != pdPASS) {
        Serial.println("EROARE: nu s-au putut porni toate taskurile");
    }

    attachInterrupt(digitalPinToInterrupt(BUTTON_PIN), button_isr, FALLING);
}

void loop() {
    // Totul se face în taskuri: loop() nu are nimic de făcut.
    delay(1000);
}
