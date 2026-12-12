package ssatr.service;

import java.util.Locale;
import java.util.Map;
import java.util.TreeMap;

/**
 * Ultima stare cunoscută a fiecărui device: ultima temperatură, momentul
 * ultimului mesaj, numărul de alarme etc.
 *
 * Este actualizată de thread-urile MessageProcessor și citită de
 * CommandConsole,
 * deci accesul trebuie sincronizat.
 */
public class Dashboard {

    // TODO 5: alegeți structura de date pentru starea device-urilor
    // (de exemplu un Map<String, ...> cu cheia deviceId)
    // și adăugați metodele de actualizare apelate din MessageProcessor.

    /** Starea unui singur device. */
    private static class DeviceState {
        double lastTemperature = Double.NaN;
        long lastSeenMs; // cand am primit ultimul mesaj (ora locala a serviciului)
        int alarmCount;
    }

    private final Map<String, DeviceState> devices = new TreeMap<>();

    /** Intoarce starea device-ului; daca e prima data cand il vedem, o creeaza. */
    private DeviceState get(String deviceId) {
        DeviceState s = devices.computeIfAbsent(deviceId, id -> new DeviceState());
        s.lastSeenMs = System.currentTimeMillis();
        return s;
    }

    public synchronized void telemetry(String deviceId, double temperature) {
        get(deviceId).lastTemperature = temperature;
    }

    public synchronized void alarm(String deviceId, double temperature, double threshold) {
        DeviceState s = get(deviceId);
        s.lastTemperature = temperature;
        s.alarmCount++;
    }

    public synchronized void status(String deviceId, String text) {
        get(deviceId); // doar actualizeaza "ultimul mesaj"
    }

    /** Afiseaza un tabel cu starea tuturor device-urilor. */
    public synchronized void print() {
        if (devices.isEmpty()) {
            System.out.println("(niciun device nu a trimis inca date)");
            return;
        }
        long now = System.currentTimeMillis();
        System.out.printf("%-12s %8s %15s %7s%n", "DEVICE", "TEMP", "ULTIMUL MESAJ", "ALARME");
        for (Map.Entry<String, DeviceState> e : devices.entrySet()) {
            DeviceState s = e.getValue();
            String temp = Double.isNaN(s.lastTemperature) ? "-" : String.format(Locale.US, "%.2f", s.lastTemperature);
            long ageSec = (now - s.lastSeenMs) / 1000;
            System.out.printf("%-12s %8s %15s %7d%n", e.getKey(), temp, "acum " + ageSec + " s", s.alarmCount);
        }
    }
}
