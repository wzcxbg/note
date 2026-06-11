package demo.highlight;

import java.time.LocalDateTime;
import java.util.List;

public final class SyntaxDemo {
    private static final String GREETING = "Hello from Java";

    public static void main(String[] args) {
        List<Integer> values = List.of(1, 2, 3, 5, 8);
        var report = new Report(GREETING, LocalDateTime.now(), values);

        // Print a formatted message and exercise control flow highlighting.
        if (report.values().size() > 3) {
            System.out.println(report.title() + ": " + report.values());
        } else {
            throw new IllegalStateException("Not enough sample values");
        }
    }

    public record Report(String title, LocalDateTime createdAt, List<Integer> values) {
        public int sum() {
            int total = 0;
            for (int value : values) {
                total += value;
            }
            return total;
        }
    }
}
