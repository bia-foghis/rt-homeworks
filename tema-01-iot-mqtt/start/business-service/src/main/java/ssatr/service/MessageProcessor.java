package ssatr.service;

import java.util.Locale;
import java.util.concurrent.BlockingQueue;

/**
 * Preia mesajele de un anumit tip ("telemetry", "alarm" sau "status") din coada
 * inbox, le salvează și actualizează dashboard-ul.
 *
 * Formatul mesajelor (câmpuri separate prin ";"):
 * telemetry: deviceId;timestamp;temperatura
 * alarm: deviceId;timestamp;temperatura;prag
 * status: deviceId;timestamp;text
 */
public class MessageProcessor implements Runnable {

    private final String kind;
    private final BlockingQueue<String> inbox;
    private final CsvStorage storage;
    private final Dashboard dashboard;

    public MessageProcessor(String kind, BlockingQueue<String> inbox, CsvStorage storage, Dashboard dashboard) {
        this.kind = kind;
        this.inbox = inbox;
        this.storage = storage;
        this.dashboard = dashboard;
    }

    @Override
    public void run() {
        // TODO 4: într-o buclă:
        // - preluați un mesaj: inbox.take()
        // - salvați mesajul în fișierul CSV: storage.append(kind, mesaj)
        // (CsvStorage este gata implementată)
        // - actualizați dashboard-ul, în funcție de kind
        // - alarmele și confirmările se afișează imediat în consolă
        // - un mesaj greșit (format invalid) nu trebuie să oprească thread-ul

        try {
            while (true) {
                String message = inbox.take().trim(); // asteapta urmatorul mesaj
                try {
                    process(message);
                } catch (IllegalArgumentException e) {
                    System.out.println("[" + kind + "] mesaj invalid ignorat: '" + message
                            + "' (" + e.getMessage() + ")");
                }
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    private void process(String message) {
        switch (kind) {
            case "telemetry": {
                String[] f = fields(message, 3); // deviceId;timestamp;temperatura
                double temp = Double.parseDouble(f[2]);
                storage.append(kind, message);
                dashboard.telemetry(f[0], temp);
                break;
            }
            case "alarm": {
                String[] f = fields(message, 4); // deviceId;timestamp;temperatura;prag
                double temp = Double.parseDouble(f[2]);
                double threshold = Double.parseDouble(f[3]);
                storage.append(kind, message);
                dashboard.alarm(f[0], temp, threshold);
                System.out.printf(Locale.US, "!!! ALARMA %s: %.2f > prag %.2f%n", f[0], temp, threshold);
                break;
            }
            case "status": {
                String[] f = fields(message, 3); // deviceId;timestamp;text
                storage.append(kind, message);
                dashboard.status(f[0], f[2]);
                System.out.println(">>> " + f[0] + ": " + f[2]);
                break;
            }
            default:
                throw new IllegalArgumentException("tip necunoscut: " + kind);
        }
    }

    /** Desparte mesajul dupa ";" si verifica numarul de campuri. */
    private static String[] fields(String message, int count) {
        String[] f = message.split(";", count);
        if (f.length != count) {
            throw new IllegalArgumentException("astept " + count + " campuri, am primit " + f.length);
        }
        return f;
    }
}
