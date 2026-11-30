package ssatr.device;

import java.util.Locale;
import java.util.concurrent.BlockingQueue;

/**
 * TASK SPORADIC: tratează alarmele de temperatură.
 *
 * Evenimentele sosesc în coada alarmEvents (puse de taskul periodic).
 * Intervalul minim între sosiri este MIN_INTERARRIVAL_MS: între două eliberări
 * ale taskului (două alarme publicate) trebuie să treacă cel puțin atât.
 * Intervalul este impus de cod: evenimentele care sosesc mai des sunt
 * respinse, ca să nu fie inundat brokerul.
 */
public class SporadicAlarmTask implements Runnable {

    static final long MIN_INTERARRIVAL_MS = 5000;

    private final String deviceId;
    private final MqttConnection mqtt;
    private final BlockingQueue<Double> alarmEvents;
    private final PeriodicTelemetryTask periodic;

    public SporadicAlarmTask(String deviceId, MqttConnection mqtt, BlockingQueue<Double> alarmEvents,
            PeriodicTelemetryTask periodic) {
        this.deviceId = deviceId;
        this.mqtt = mqtt;
        this.alarmEvents = alarmEvents;
        this.periodic = periodic;
    }

    @Override
    public void run() {
        // TODO 2: implementați taskul sporadic:
        // - așteptați un eveniment: alarmEvents.take()
        // - dacă de la ultima eliberare au trecut mai puțin de
        // MIN_INTERARRIVAL_MS, respingeți evenimentul (afișați un mesaj)
        // - altfel publicați pe Config.alarmTopic(deviceId) mesajul
        // "deviceId;timestamp;temperatura;prag"
        // (pragul curent poate fi transmis împreună cu temperatura sau
        // citit din PeriodicTelemetryTask; alegeți și justificați în raport)
        //
        // Vezi exemplul exemple/01-taskuri/.../SporadicTaskExample.java

        long lastRelease = 0; // momentul ultimei alarme publicate
        boolean first = true; // prima alarma e acceptata mereu

        try {
            while (true) {
                // asteaptă (blocat, fara să consume procesor) urmatorul eveniment
                double t = alarmEvents.take();
                long now = System.nanoTime();

                // verifică intervalul minim intre sosiri
                if (!first) {
                    long sinceLastMs = (now - lastRelease) / 1_000_000;
                    if (sinceLastMs < MIN_INTERARRIVAL_MS) {
                        System.out.printf("[sporadic] RESPINS %.2f: au trecut doar %d ms (minim %d ms)%n",
                                t, sinceLastMs, MIN_INTERARRIVAL_MS);
                        continue; // sari peste, așteaptă următorul eveniment
                    }
                }
                first = false;
                lastRelease = now;

                // publica alarma
                double threshold = periodic.getThreshold();
                String msg = deviceId + ";" + System.currentTimeMillis() + ";"
                        + String.format(Locale.US, "%.2f", t) + ";"
                        + String.format(Locale.US, "%.2f", threshold);
                mqtt.publish(Config.alarmTopic(deviceId), msg);
                System.out.println("[sporadic] ALARMA publicata: " + msg);
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }
}
