import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.io.PrintWriter;
import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.atomic.AtomicInteger;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.sql.Connection;
import java.sql.DriverManager;
import java.sql.PreparedStatement;
import java.sql.ResultSet;
import java.sql.SQLException;
import java.sql.Statement;


public class ChatServer {
    private static final String HOST = "10.10.10.2";
    private static final int PORT = 5000;
    private static final String DB_URL = "jdbc:sqlite:../database/chat_users.db";

    private static final AtomicInteger CLIENT_SEQ = new AtomicInteger(1);
    private static final ConcurrentHashMap<Integer, ClientHandler> CLIENTS = new ConcurrentHashMap<>();
    private static final ConcurrentHashMap<String, ClientHandler> ONLINE_USERS = new ConcurrentHashMap<>();

    public static void main(String[] args) {
        initDatabase();

        try (ServerSocket serverSocket = new ServerSocket()) {
            serverSocket.bind(new InetSocketAddress(HOST, PORT));
            System.out.println("[SERVER] Listening on " + HOST + ":" + PORT);

            while (true) {
                Socket clientSocket = serverSocket.accept();
                int clientId = CLIENT_SEQ.getAndIncrement();

                ClientHandler handler = new ClientHandler(clientId, clientSocket);
                CLIENTS.put(clientId, handler);

                Thread thread = new Thread(handler, "client-" + clientId);
                thread.start();

                System.out.println("[+] Connected: " + ClientHandler.formatRemote(clientSocket));
            }
        } catch (IOException e) {
            System.out.println("[SERVER] Fatal error: " + e.getMessage());
            e.printStackTrace();
        }
    }

    static class ClientHandler implements Runnable {
        private final int clientId;
        private final Socket socket;

        private boolean loggedIn;
        private String username;
        private String displayName;
        private PrintWriter writer;
        private final Object sendLock = new Object();

        ClientHandler(int clientId, Socket socket) {
            this.clientId = clientId;
            this.socket = socket;
        }

        @Override
        public void run() {
            try (
                    BufferedReader reader = new BufferedReader(
                            new InputStreamReader(socket.getInputStream(), StandardCharsets.UTF_8)
                    );
            ) {
                this.writer = new PrintWriter(
                        new OutputStreamWriter(socket.getOutputStream(), StandardCharsets.UTF_8), true
                );

                sendLine("INFO|Welcome to HW2 Chat Server");
                sendLine("INFO|Use SIGNUP or LOGIN first");
                sendLine("READY");

                String line;
                while ((line = reader.readLine()) != null) {
                    line = line.trim();
                    if (line.isEmpty()) {
                        sendLine("ERR|empty command");
                        continue;
                    }
                    
                    boolean shouldClose = processCommand(line);
                    if (shouldClose) {
                        break;
                    }
                }
            } catch (IOException e) {
                System.out.println("[SERVER] Client#" + clientId + " error: " + e.getMessage());
            } finally {
                cleanup();
            }
        }
        
        private boolean processCommand(String line) {
            String[] parts = line.split("\\|", 4);
            String command = parts[0].trim().toUpperCase();

            System.out.println("[REQ " + formatRemote(socket) + "] " + command);

            switch (command) {
                case "SIGNUP":
                    handleSignup(parts);
                    return false;
                case "LOGIN":
                    handleLogin(parts);
                    return false;
                case "LIST":
                    handleList();
                    return false;
                case "MSG":
                    handleMsg(parts);
                    return false;
                case "QUIT":
                    sendLine("Bye");
                    return true;
                default:
                    sendLine("ERR|unknown command");
                    return false;
            }
        }

        private void handleSignup(String[] parts) {
            if (parts.length < 4) {
                sendLine("ERR|usage: LOGIN|username|password");
                return;
            }

            String username = parts[1].trim();
            String password = parts[2].trim();
            String displayName = parts[3].trim();

            if (username.isEmpty() || displayName.isEmpty() || password.isEmpty()) {
                sendLine("ERR|user name, display name or password is empty");
                return;
            }

            boolean success = createUser(username, password, displayName);
            if (!success) {
                sendLine("ERR|username already exists or DB error");
                return;
            }

            sendLine("OK|signup");
        }

        private void handleLogin(String[] parts) {
            if (parts.length < 3) {
                sendLine("ERR|usage: LOGIN|username|password");
                return;
            }

            if (loggedIn) {
                sendLine("ERR|already logged in");
                return;
            }

            String username = parts[1].trim();
            String password = parts[2].trim();

            User user = verifyLogin(username, password);
            if (user == null) {
                sendLine("ERR|invalid username or password");
                return;
            }

            this.username = user.username;
            this.displayName = user.displayName;

            if (ONLINE_USERS.putIfAbsent(displayName, this) != null) {
                sendLine("ERR|user already logged in");
                return;
            }

            this.loggedIn = true;

            System.out.println("[LOGIN] " + displayName + " logged in");
            sendLine("OK|LOGIN|" + this.username + "|" + this.displayName);
            broadcastInfo(displayName + " joined the chat.", this);
        }

        private void handleList() {
            if (!loggedIn) {
                sendLine("ERR|login required");
                return;
            }

            String users = String.join(", ", ONLINE_USERS.keySet());
            sendLine("INFO|Online users: " + users);
        }

        private void handleMsg(String[] parts) {
            if (!loggedIn) {
                sendLine("ERR|login required");
                return;
            }

            if (parts.length < 2) {
                sendLine("ERR|usage: MSG|message");
                return;
            }

            String message = parts[1].trim();
            if (message.isEmpty()) {
                sendLine("ERR|empty message");
                return;
            }

            System.out.println("[CHAT] " + displayName + ": " + message);
            broadcast("[" + displayName + "] " + message, this);
            sendLine("OK|MSG");
        }

        private static void broadcast(String message, ClientHandler exclude) {
            for (ClientHandler handler : ONLINE_USERS.values()) {
                if (handler != exclude) {
                    handler.sendLine(message);
                }
            }
        }

        private static void broadcastInfo(String message, ClientHandler exclude) {
            for (ClientHandler handler : ONLINE_USERS.values()) {
                if (handler != exclude) {
                    handler.sendLine("INFO|" + message);
                }
            }
        }

        private void sendLine(String message) {
            synchronized (sendLock) {
                if (writer != null) {
                    writer.println(message);
                    writer.flush();
                }
            }
        }

        private static String formatRemote(Socket socket) {
            InetSocketAddress remote = (InetSocketAddress) socket.getRemoteSocketAddress();
            return "('" + remote.getAddress().getHostAddress() + "', " + remote.getPort() + ")";
        }

        private void cleanup() {
            boolean wasLoggedIn = loggedIn && username != null;

            if (displayName != null) {
                ONLINE_USERS.remove(displayName);
            }

            CLIENTS.remove(clientId);

            try {
                socket.close();
            } catch (IOException ignored) {
            }

            if (wasLoggedIn) {
                System.out.println("[-] " + displayName + " disconnected");
                broadcastInfo(displayName + " left the chat.", this);
            } else {
                System.out.println("[-] Client#" + clientId + " disconnected");
            }
        }
    }

    private static class User {
        String username;
        String displayName;

        User(String username, String displayName) {
            this.username = username;
            this.displayName = displayName;
        }
    }

    private static void initDatabase() {
        String sql = """ 
        CREATE TABLE IF NOT EXISTS users (
            username TEXT PRIMARY KEY,
            display_name TEXT NOT NULL,
            password_hash TEXT NOT NULL
        )
        """;


        try (Connection conn = DriverManager.getConnection(DB_URL);
             Statement stmt = conn.createStatement()) {

            stmt.execute(sql);
            System.out.println("[DB] users table is ready.");

        } catch (SQLException e) {
            System.out.println("[DB] Initialization error: " + e.getMessage());
            e.printStackTrace();
        }
    }

    private static String md5(String raw) {
        try {
            MessageDigest md = MessageDigest.getInstance("MD5");
            byte[] digest = md.digest(raw.getBytes(StandardCharsets.UTF_8));

            StringBuilder sb = new StringBuilder();
            for (byte b : digest) {
                sb.append(String.format("%02x", b));
            }
            return sb.toString();

        } catch (NoSuchAlgorithmException e) {
            throw new RuntimeException("MD5 algorithm not available", e);
        }
    }

    private static boolean createUser(String username, String rawPassword, String displayName) {
        String sql = "INSERT INTO users (username, display_name, password_hash) VALUES (?, ?, ?)";

        try (Connection conn = DriverManager.getConnection(DB_URL);
             PreparedStatement pstmt = conn.prepareStatement(sql)) {

            String passwordHash = md5(rawPassword);

            pstmt.setString(1, username);
            pstmt.setString(2, displayName);
            pstmt.setString(3, passwordHash);
            pstmt.executeUpdate();

            return true;

        } catch (SQLException e) {
            return false;
        }
    }

    private static User verifyLogin(String username, String rawPassword) {
        String sql = "SELECT username, display_name, password_hash FROM users WHERE username = ?";

        try (Connection conn = DriverManager.getConnection(DB_URL);
             PreparedStatement pstmt = conn.prepareStatement(sql)) {

            pstmt.setString(1, username);

            try (ResultSet rs = pstmt.executeQuery()) {
                if (!rs.next()) {
                    return null;
                }

                String savedHash = rs.getString("password_hash");
                String inputHash = md5(rawPassword);

                if (!savedHash.equals(inputHash)) {
                    return null;
                }

                String displayName = rs.getString("display_name");
                if (displayName == null || displayName.isBlank()) {
                    displayName = username;
                }

                return new User(username, displayName);
            }

        } catch (SQLException e) {
            return null;
        }
    }
}
