package ssatr.device;

import java.util.Locale;
import java.util.concurrent.BlockingQueue;

/**
 * TASK APERIODIC: execută comenzile primite de la business service.
 *
 * Comenzile sosesc oricând, pe MQTT, fără un interval minim între ele, și sunt
 * puse în coada commands. Fiecare comandă eliberează un job al taskului.
 * Comenzi care trebuie suportate:
 *
 * SET_INTERVAL <ms> schimbă perioada T a taskului periodic
 * SET_THRESHOLD <valoare> schimbă pragul de alarmă
 * RESET readuce senzorul la valoarea inițială
 * STATUS raportează perioada și pragul curente
 *
 * După executarea fiecărei comenzi, device-ul publică pe
 * Config.statusTopic(deviceId)
 * o confirmare: "deviceId;timestamp;text", de exemplu
 * "device-1;1727600000000;OK SET_INTERVAL 1000".
 */
public class AperiodicCommandTask implements Runnable {

    private final String deviceId;
    private final TemperatureSensor sensor;
    private final MqttConnection mqtt;
    private final BlockingQueue<String> commands;
    private final PeriodicTelemetryTask periodic;

    public AperiodicCommandTask(String deviceId, TemperatureSensor sensor, MqttConnection mqtt,
            BlockingQueue<String> commands, PeriodicTelemetryTask periodic) {
        this.deviceId = deviceId;
        this.sensor = sensor;
        this.mqtt = mqtt;
        this.commands = commands;
        this.periodic = periodic;
    }

    @Override
    public void run() {
        // TODO 3: implementați taskul aperiodic:
        // - preluați comenzile din coadă: commands.take()
        // - separați numele comenzii de parametru: command.split(" ")
        // - executați comanda (periodic.setPeriodMs(...), sensor.reset() etc.)
        // - publicați confirmarea pe Config.statusTopic(deviceId)
        // - o comandă necunoscută sau un parametru invalid nu trebuie să
        // oprească taskul: publicați "ERROR <motiv>"
        //
        // Vezi exemplul exemple/01-taskuri/.../AperiodicTaskExample.java

        try {
            while (true) {
                String command = commands.take().trim(); // asteapta urmatoarea comanda
                String reply;
                try {
                    reply = execute(command);
                } catch (IllegalArgumentException e) {
                    reply = "ERROR " + e.getMessage();
                }
                String msg = deviceId + ";" + System.currentTimeMillis() + ";" + reply;
                mqtt.publish(Config.statusTopic(deviceId), msg);
                System.out.println("[aperiodic] '" + command + "' -> " + reply);
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    private String execute(String command) {
        String[] parts = command.split("\\s+"); // "SET_INTERVAL 1000" -> ["SET_INTERVAL", "1000"]
        String name = parts[0].toUpperCase();

        switch (name) {
            case "SET_INTERVAL": {
                long ms = Long.parseLong(param(parts));
                if (ms <= 0) {
                    throw new IllegalArgumentException("intervalul trebuie sa fie > 0: " + ms);
                }
                periodic.setPeriodMs(ms);
                return "OK SET_INTERVAL " + ms;
            }
            case "SET_THRESHOLD": {
                double value = Double.parseDouble(param(parts));
                periodic.setThreshold(value);
                return "OK SET_THRESHOLD " + String.format(Locale.US, "%.2f", value);
            }
            case "RESET":
                sensor.reset();
                return "OK RESET";
            case "STATUS":
                return "OK STATUS interval=" + periodic.getPeriodMs()
                        + " threshold=" + String.format(Locale.US, "%.2f", periodic.getThreshold());
            default:
                throw new IllegalArgumentException("comanda necunoscuta: " + command);
        }
    }

    // intoarce parametrul comenzii (al doilea cuvant) sau arunca eroare daca
    // lipseste
    private String param(String[] parts) {
        if (parts.length < 2) {
            throw new IllegalArgumentException("lipseste parametrul pentru " + parts[0]);
        }
        return parts[1];
    }
}
