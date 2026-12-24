import java.awt.EventQueue;
import java.awt.KeyboardFocusManager;
import java.awt.event.KeyEvent;
import java.io.FileOutputStream;
import java.io.PrintStream;
import java.util.ArrayList;
import java.util.List;
import javax.swing.JFrame;
import javax.swing.JTextArea;

/** The key path of IntelliJ IDEA and Android Studio: AWT over IMM32. */
public class HostKeys {
    public static void main(String[] arguments) throws Exception {
        PrintStream out = new PrintStream(new FileOutputStream(arguments[0]), true, "UTF-8");
        EventQueue.invokeLater(() -> {
            JFrame frame = new JFrame("RIMES Java host");
            JTextArea area = new JTextArea();
            List<String> keys = new ArrayList<>();
            KeyboardFocusManager.getCurrentKeyboardFocusManager().addKeyEventDispatcher(event -> {
                int code = event.getKeyCode();
                boolean mark = code >= KeyEvent.VK_F6 && code <= KeyEvent.VK_F12;
                if (event.getID() == KeyEvent.KEY_PRESSED && !mark) keys.add("down:" + KeyEvent.getKeyText(code));
                if (event.getID() == KeyEvent.KEY_RELEASED && !mark) keys.add("up:" + KeyEvent.getKeyText(code));
                if (event.getID() == KeyEvent.KEY_RELEASED && mark) {
                    out.println(KeyEvent.getKeyText(code) + " | keys: " + String.join(" ", keys) + " | text: " + area.getText());
                    keys.clear();
                    area.setText("");
                    if (code == KeyEvent.VK_F12) System.exit(0);
                }
                return false;
            });
            frame.setDefaultCloseOperation(JFrame.EXIT_ON_CLOSE);
            frame.add(area);
            frame.setSize(520, 260);
            frame.setAlwaysOnTop(true);
            frame.setVisible(true);
            area.requestFocusInWindow();
        });
        Thread.sleep(60000);
        out.println("timeout");
        System.exit(4);
    }
}
