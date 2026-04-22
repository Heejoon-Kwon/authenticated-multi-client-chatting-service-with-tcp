import socket
import sys
import threading
import tty
import termios

HOST = "10.10.10.2"
PORT = 5000
BUF_SIZE = 1024

running = True
chat_mode = False
prompt_shown = False

my_username = ""
my_display_name = ""

console_lock = threading.Lock()


def recv_line(sock: socket.socket) -> str | None:
    data = bytearray()

    while True:
        try:
            chunk = sock.recv(1)
        except OSError:
            return None

        if not chunk:
            if len(data) == 0:
                return None
            break

        if chunk in (b"\n", b"\r"):
            break

        data.extend(chunk)

    return data.decode("utf-8", errors="replace")


def send_line(sock: socket.socket, line: str) -> bool:
    try:
        sock.sendall((line + "\n").encode("utf-8"))
        return True
    except OSError:
        return False


def show_menu() -> None:
    print("=== Python Client ===")
    print("1. Login")
    print("2. Sign Up")
    print("3. Quit")

def read_password_masked(prompt: str) -> str:
    fd = sys.stdin.fileno()
    old_settings = termios.tcgetattr(fd)
    chars: list[str] = []

    print(prompt, end="", flush=True)

    try:
        tty.setraw(fd)

        while True:
            ch = sys.stdin.read(1)

            if ch in ("\n", "\r"):
                print()
                break

            if ch in ("\x7f", "\b"):
                if chars:
                    chars.pop()
                    print("\b \b", end="", flush=True)
                continue

            if ch == "\x03":
                raise KeyboardInterrupt

            chars.append(ch)
            print("*", end="", flush=True)

    finally:
        termios.tcsetattr(fd, termios.TCSADRAIN, old_settings)

    return "".join(chars)


def show_chat_help() -> None:
    print("Commands:")
    print("  /list  -> show online users")
    print("  /quit  -> exit")
    print("  anything else will be sent as chat message")
    print()

def clear_current_line() -> None:
    sys.stdout.write("\r\033[2K")
    sys.stdout.flush()

def print_prompt() -> None:
    global prompt_shown
    if not prompt_shown:
        print(f"{my_display_name}> ", end="", flush=True)
        prompt_shown = True


def parse_login_ok(line: str) -> tuple[str, str] | None:
    parts = line.split("|", 3)
    if len(parts) != 4:
        return None
    if parts[0] != "OK" or parts[1] != "LOGIN":
        return None
    return parts[2], parts[3]


def handle_server_line(line: str) -> None:
    global running, prompt_shown

    if line == "OK|MSG":
        return

    if line.startswith("INFO|"):
        print(f"\n[INFO] {line[5:]}\n")
        prompt_shown = False
    elif line.startswith("ERR|"):
        print(f"\n[ERROR] {line[4:]}")
        prompt_shown = False
    elif line == "Bye":
        print("Bye.")
        running = False
    else:
        print(f"{line}")
        prompt_shown = False


def receiver_thread(sock: socket.socket) -> None:
    global running, prompt_shown

    while running:
        line = recv_line(sock)

        if line is None:
            with console_lock:
                print("\n[CLIENT] Server closed connection")
            running = False
            break

        with console_lock:
            if prompt_shown:
                clear_current_line()
                prompt_shown = False

            handle_server_line(line)

            if running and chat_mode:
                print_prompt()

        if not running:
            break


def main() -> int:
    global running, chat_mode, prompt_shown
    global my_username, my_display_name

    host = HOST
    port = PORT

    try:
        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        sock.connect((host, port))
    except OSError as e:
        print(f"[CLIENT] connect error: {e}")
        return 1

    while True:
        line = recv_line(sock)
        if line is None:
            print("[CLIENT] Server closed connection")
            sock.close()
            return 1

        if line == "READY":
            print("READY")
            break

        if line.startswith("INFO|"):
            print(f"[INFO] {line[5:]}")
        elif line.startswith("ERR|"):
            print(f"[ERROR] {line[4:]}")
        else:
            print(line)

    while running and not chat_mode:
        show_menu()
        choice = input("Client Menu> ").strip()

        if choice == "1":
            username = input("Username: ").strip()
            password = read_password_masked("Password: ").strip()

            out = f"LOGIN|{username}|{password}"
            if not send_line(sock, out):
                print("[CLIENT] send error")
                running = False
                break

            response = recv_line(sock)
            if response is None:
                print("[CLIENT] Server closed connection")
                running = False
                break

            parsed = parse_login_ok(response)
            if parsed is not None:
                my_username, my_display_name = parsed
                print(f"\n[OK] Login successful. Welcome, {my_display_name}.\n")
                chat_mode = True
                break
            elif response.startswith("ERR|"):
                print(f"[ERROR] {response[4:]}\n")
            else:
                print(f"{response}\n")

        elif choice == "2":
            username = input("New username: ").strip()
            password = read_password_masked("New password: ").strip()
            display_name = input("Display name: ").strip()

            out = f"SIGNUP|{username}|{password}|{display_name}"
            if not send_line(sock, out):
                print("[CLIENT] send error")
                running = False
                break

            response = recv_line(sock)
            if response is None:
                print("[CLIENT] Server closed connection")
                running = False
                break

            if response == "OK|signup":
                print("\n[OK] Signup successful\n")
            elif response.startswith("ERR|"):
                print(f"[ERROR] {response[4:]}\n")
            else:
                print(f"{response}\n")

        elif choice == "3":
            send_line(sock, "QUIT")
            sock.close()
            return 0

        else:
            print("[ERROR] Invalid menu selection\n")

    if not running:
        sock.close()
        return 0

    show_chat_help()

    t = threading.Thread(target=receiver_thread, args=(sock,), daemon=True)
    t.start()

    try:
        while running:
            with console_lock:
                print_prompt()

            line = sys.stdin.readline()
            if not line:
                break

            with console_lock:
                prompt_shown = False

            user_input = line.rstrip("\r\n")

            if not user_input:
                continue

            if user_input == "/list":
                out = "LIST"
            elif user_input == "/quit":
                out = "QUIT"
            else:
                out = f"MSG|{user_input}"

            if not send_line(sock, out):
                print("[CLIENT] send error")
                running = False
                break

            if out == "QUIT":
                break
    finally:
        running = False
        try:
            sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        sock.close()
        t.join(timeout=1.0)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())