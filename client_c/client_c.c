#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <pthread.h>
#include <termios.h>

#define HOST "10.10.10.2"
#define PORT 5000
#define BUF_SIZE 1024

static pthread_mutex_t console_lock = PTHREAD_MUTEX_INITIALIZER;

static int prompt_shown = 0;
static volatile int running = 1;
static volatile int chat_mode = 0;
static char my_username[128] = "";
static char my_display_name[128] = "";

static void show_menu(void);
static int read_password_masked(char *buf, size_t size);
static void trim_newline(char *s);
static void print_prompt(void);
static void clear_current_line(void);
static int send_line(int sockfd, const char *line);
static ssize_t recv_line(int sockfd, char *buf, size_t maxlen);
static void show_chat_help(void);
static void handle_server_line(const char *line);
static void *receiver_thread(void *arg);

int main(void) {
    int sockfd;
    struct sockaddr_in server_addr;
    char buffer[BUF_SIZE];

    sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd < 0) {
        perror("socket");
        return 1;
    }

    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(PORT);

    if (inet_pton(AF_INET, HOST, &server_addr.sin_addr) <= 0) {
        perror("inet_pton");
        close(sockfd);
        return 1;
    }

    if (connect(sockfd, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        perror("connect");
        close(sockfd);
        return 1;
    }

    while (1) {
        ssize_t n = recv_line(sockfd, buffer, sizeof(buffer));
        if (n <= 0) {
            printf("[CLIENT] Server closed connection\n");
            close(sockfd);
            return 1;
        }

        if (strcmp(buffer, "READY") == 0) {
            printf("READY\n");
            break;
        }
        
        if (strncmp(buffer, "INFO|", 5) == 0) {
            printf("[INFO] %s\n", buffer + 5);
        } else if (strncmp(buffer, "ERR|", 4) == 0) {
            printf("[ERROR] %s\n", buffer + 4);
        } else {
            printf("%s\n", buffer);
        }
    }

    while (running && !chat_mode) {
        char choice[32];
        char out[BUF_SIZE];

        show_menu();
        printf("Client Menu> ");
        fflush(stdout);

        if (fgets(choice, sizeof(choice), stdin) == NULL) {
            close(sockfd);
            return 1;
        }
        trim_newline(choice);

        if (strcmp(choice, "1") == 0) {
            char username[128];
            char password[128];

            printf("Username: ");
            fflush(stdout);
            fgets(username, sizeof(username), stdin);
            trim_newline(username);

            printf("Password: ");
            fflush(stdout);
            if (read_password_masked(password, sizeof(password)) < 0) {
                printf("[ERROR] Failed to read password\n");
                continue;
            }

            snprintf(out, sizeof(out), "LOGIN|%s|%s", username, password);
            send_line(sockfd, out);

            if (recv_line(sockfd, buffer, sizeof(buffer)) <= 0) {
                printf("[CLIENT] Server closed connection\n");
                return 0;
            }

            if (strncmp(buffer, "OK|LOGIN|", 9) == 0) {
                char *rest = buffer + 9;
                char *sep = strchr(rest, '|');

                *sep = '\0';
                snprintf(my_username, sizeof(my_username), "%s", rest);
                snprintf(my_display_name, sizeof(my_display_name), "%s", sep + 1);

                printf("\n[OK] Login successful. Welcome, %s.\n\n", my_display_name);
                chat_mode = 1;
                break;
            } else if (strncmp(buffer, "ERR|", 4) == 0) {
                printf("[ERROR] %s\n\n", buffer + 4);
            } else {
                printf("%s\n\n", buffer);
            }

        } else if (strcmp(choice, "2") == 0) {
            char username[128];
            char display_name[128];
            char password[128];

            printf("New username: ");
            fflush(stdout);
            fgets(username, sizeof(username), stdin);
            trim_newline(username);
            
            printf("New password: ");
            fflush(stdout);
            if (read_password_masked(password, sizeof(password)) < 0) {
                printf("[ERROR] Failed to read password\n");
                continue;
            }

            printf("Display name: ");
            fflush(stdout);
            fgets(display_name, sizeof(display_name), stdin);
            trim_newline(display_name);

            snprintf(out, sizeof(out), "SIGNUP|%s|%s|%s", username, password, display_name);
            send_line(sockfd, out);

            if (recv_line(sockfd, buffer, sizeof(buffer)) <= 0) {
                printf("[CLIENT] Server closed connection\n");
                return 0;
            }

            if (strcmp(buffer, "OK|signup") == 0) {
                printf("\n[OK] Signup successful\n\n");
            } else if (strncmp(buffer, "ERR|", 4) == 0) {
                printf("[ERROR] %s\n\n", buffer + 4);
            } else {
                printf("%s\n\n", buffer);
            }

        } else if (strcmp(choice, "3") == 0) {
            send_line(sockfd, "QUIT");
            close(sockfd);
            return 0;
        } else {
            printf("[ERROR] Invalid menu selection\n\n");
        }
    }

    show_chat_help();
    
    pthread_t tid;

    if (pthread_create(&tid, NULL, receiver_thread, &sockfd) != 0) {
        perror("pthread_create");
        close(sockfd);
        return 1;
    }

    while (running) {
        char input[BUF_SIZE - 4];
        char out[BUF_SIZE];

        pthread_mutex_lock(&console_lock);
        print_prompt();
        pthread_mutex_unlock(&console_lock);

        if (fgets(input, sizeof(input), stdin) == NULL) {
            close(sockfd);
            return 1;
        }

        pthread_mutex_lock(&console_lock);
        prompt_shown = 0;
        pthread_mutex_unlock(&console_lock);

        trim_newline(input);

        if (strlen(input) == 0) {
            continue;
        }

        if (strcmp(input, "/list") == 0) {
            snprintf(out, sizeof(out), "LIST");
        } else if (strcmp(input, "/quit") == 0) {
            snprintf(out, sizeof(out), "QUIT");
        } else {
            snprintf(out, sizeof(out), "MSG|%s", input);
        }

        if (send_line(sockfd, out) < 0) {
            perror("send");
            running = 0;
            break;
        }

        if (strcmp(out, "QUIT") == 0) {
            break;
        }
    }

    running = 0;
    shutdown(sockfd, SHUT_RDWR);
    pthread_join(tid, NULL);
    close(sockfd);

    return 0;
}

static void show_menu(void) {
    printf("=== C Client ===\n");
    printf("1. Login\n");
    printf("2. Sign Up\n");
    printf("3. Quit\n");
}

static int read_password_masked(char *buf, size_t size) {
    struct termios oldt, newt;
    int ch;
    size_t len = 0;

    if (tcgetattr(STDIN_FILENO, &oldt) != 0) {
        return -1;
    }

    newt = oldt;
    newt.c_lflag &= ~(ECHO | ICANON);

    if (tcsetattr(STDIN_FILENO, TCSANOW, &newt) != 0) {
        return -1;
    }

    while ((ch = getchar()) != '\n' && ch != '\r' && ch != EOF) {
        if (ch == 127 || ch == '\b') {
            if (len > 0) {
                len--;
                printf("\b \b");
                fflush(stdout);
            }
            continue;
        }

        if (len < size - 1) {
            buf[len++] = (char)ch;
            printf("*");
            fflush(stdout);
        }
    }

    buf[len] = '\0';
    printf("\n");
    fflush(stdout);

    tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
    return 0;
}

static void clear_current_line(void) {
    printf("\r\033[2K");
    fflush(stdout);
}

static void print_prompt(void) {
    if (prompt_shown == 0) {
        printf("%s> ", my_display_name);
        fflush(stdout);
        prompt_shown = 1;
    }
}

static void trim_newline(char *s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r')) {
        s[len - 1] = '\0';
        len--;
    }
}

static int send_line(int sockfd, const char *line) {
    char out[1024];
    int n = snprintf(out, sizeof(out), "%s\n", line);
    if (n < 0 || n >= (int)sizeof(out)) {
        return -1;
    }

    return send(sockfd, out, n, 0);
}

static ssize_t recv_line(int sockfd, char *buf, size_t maxlen) {
    size_t i = 0;

    while (i < maxlen - 1) {
        char c;
        ssize_t n = recv(sockfd, &c, 1, 0);

        if (n == 0) {
            if (i == 0) {
                return 0;
            }
            break;
        }

        if (n < 0) {
            return -1;
        }

        if (c == '\n' || c == '\r') {
            break;
        }

        buf[i++] = c;
    }

    buf[i] = '\0';

    return (ssize_t)i;
}

static void show_chat_help(void) {
    printf("Commands:\n");
    printf("  /list  -> show online users\n");
    printf("  /quit  -> exit\n");
    printf("  anything else will be sent as chat message\n\n");
}

static void handle_server_line(const char *line) {
    if (strcmp(line, "OK|MSG") == 0) {
        return;
    }

    if (strncmp(line, "INFO|", 5) == 0) {
        printf("\n[INFO] %s\n\n", line + 5);
        prompt_shown = 0;
    } else if (strncmp(line, "ERR|", 4) == 0) {
        printf("\n[ERROR] %s\n", line + 4);
        prompt_shown = 0;
    } else if (strcmp(line, "Bye") == 0) {
        printf("\nBye.\n");
        running = 0;
    } else {
        printf("%s\n", line);
        prompt_shown = 0;
    }
}

static void *receiver_thread(void *arg) {
    int sockfd = *(int *)arg;
    char buffer[BUF_SIZE];

    while (running) {
        ssize_t n = recv_line(sockfd, buffer, sizeof(buffer));

        if (n == 0) {
            printf("\n[CLIENT] Server closed connection\n");
            running = 0;
            break;
        }

        if (n < 0) {
            perror("\nrecv");
            running = 0;
            break;
        }
        
        pthread_mutex_lock(&console_lock);

        if (prompt_shown) {
            clear_current_line();
            prompt_shown = 0;
        }

        handle_server_line(buffer);

        if (running && chat_mode) {
            print_prompt();
        }

        pthread_mutex_unlock(&console_lock);

        if (!running) {
            break;
        }
    }

    return NULL;
}