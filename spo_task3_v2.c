#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "ntfs_builder.h"
#include "ntfs_image.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#ifdef _WIN32
typedef SOCKET FtpSocket;
#define FTP_INVALID_SOCKET INVALID_SOCKET
#define ftp_close_socket closesocket
#else
typedef int FtpSocket;
#define FTP_INVALID_SOCKET (-1)
#define ftp_close_socket close
#endif

typedef int (*FsWriteFn)(void *ctx, const unsigned char *data, size_t size);

typedef struct FsSession {
    NtfsImage image;
    unsigned long long cwd_record;
    char cwd_path[NTFS_PATH_MAX];
} FsSession;

static int stdout_write_fn(void *ctx, const unsigned char *data, size_t size) {
    FILE *out = (FILE *)ctx;
    return fwrite(data, 1u, size, out) == size;
}

static void trim_right(char *s) {
    size_t n = strlen(s);
    while (n > 0u && isspace((unsigned char)s[n - 1u])) {
        s[--n] = '\0';
    }
}

static char *trim_left(char *s) {
    while (*s != '\0' && isspace((unsigned char)*s)) {
        s++;
    }
    return s;
}

static void print_virtual_path(const char *path) {
    if (path == NULL || path[0] == '\0') {
        printf("/");
    } else {
        printf("%s", path);
    }
}

static void path_parent(char *path) {
    char *slash;
    if (strcmp(path, "/") == 0) {
        return;
    }
    slash = strrchr(path, '/');
    if (slash == NULL || slash == path) {
        strcpy(path, "/");
    } else {
        *slash = '\0';
    }
}

static int path_append(char *path, size_t path_size, const char *name) {
    size_t len = strlen(path);
    size_t name_len = strlen(name);
    if (strcmp(path, "/") == 0) {
        len = 0u;
    }
    if (len + name_len + 2u >= path_size) {
        return 0;
    }
    if (len == 0u) {
        snprintf(path, path_size, "/%s", name);
    } else {
        snprintf(path + len, path_size - len, "/%s", name);
    }
    return 1;
}

static int resolve_path(FsSession *session, const char *input, NtfsEntry *entry,
                        char *resolved_path) {
    char work[NTFS_PATH_MAX];
    char path[NTFS_PATH_MAX];
    char *part;
    char *save = NULL;
    unsigned long long current;

    if (input == NULL || input[0] == '\0') {
        if (!ntfs_get_entry(&session->image, session->cwd_record, entry)) {
            return 0;
        }
        if (resolved_path != NULL) {
            snprintf(resolved_path, NTFS_PATH_MAX, "%s", session->cwd_path);
        }
        return 1;
    }
    current = input[0] == '/' ? session->image.root_record : session->cwd_record;
    snprintf(path, sizeof(path), "%s", input[0] == '/' ? "/" : session->cwd_path);
    snprintf(work, sizeof(work), "%s", input[0] == '/' ? input + 1 : input);
    part = strtok_r(work, "/", &save);
    while (part != NULL) {
        if (strcmp(part, ".") == 0 || part[0] == '\0') {
            part = strtok_r(NULL, "/", &save);
            continue;
        }
        if (strcmp(part, "..") == 0) {
            NtfsEntry cur_entry;
            if (!ntfs_get_entry(&session->image, current, &cur_entry)) {
                return 0;
            }
            current = cur_entry.parent_id;
            path_parent(path);
        } else {
            NtfsEntry child;
            if (!ntfs_find_child(&session->image, current, part, &child)) {
                return 0;
            }
            current = child.record_id;
            if (!path_append(path, sizeof(path), child.name)) {
                return 0;
            }
        }
        part = strtok_r(NULL, "/", &save);
    }
    if (!ntfs_get_entry(&session->image, current, entry)) {
        return 0;
    }
    if (resolved_path != NULL) {
        snprintf(resolved_path, NTFS_PATH_MAX, "%s", path);
    }
    return 1;
}

static int fs_change_directory(FsSession *session, const char *arg, char *path_out) {
    NtfsEntry entry;
    char path[NTFS_PATH_MAX];
    if (!resolve_path(session, arg, &entry, path) || !entry.is_dir) {
        return 0;
    }
    session->cwd_record = entry.record_id;
    snprintf(session->cwd_path, sizeof(session->cwd_path), "%s", path);
    if (path_out != NULL) {
        snprintf(path_out, NTFS_PATH_MAX, "%s", session->cwd_path);
    }
    return 1;
}

typedef struct ListCtx {
    int names_only;
    const char *line_end;
    FsWriteFn writer;
    void *writer_ctx;
    int ok;
} ListCtx;

static int list_visitor(const NtfsEntry *entry, void *ctx_ptr) {
    char line[512];
    ListCtx *ctx = (ListCtx *)ctx_ptr;
    int written;

    if (ctx->names_only) {
        written = snprintf(line, sizeof(line), "%s%s", entry->name, ctx->line_end);
    } else {
        written = snprintf(line, sizeof(line), "%c %10llu %s%s",
                           entry->is_dir ? 'd' : '-', entry->size, entry->name,
                           ctx->line_end);
    }
    if (written < 0 || (size_t)written >= sizeof(line) ||
        !ctx->writer(ctx->writer_ctx, (const unsigned char *)line, (size_t)written)) {
        ctx->ok = 0;
        return 0;
    }
    return 1;
}

static int fs_write_listing(FsSession *session, const char *arg, int names_only,
                            const char *line_end, FsWriteFn writer, void *writer_ctx,
                            char *path_out) {
    NtfsEntry entry;
    ListCtx ctx;
    char path[NTFS_PATH_MAX];

    if (!resolve_path(session, arg, &entry, path) || !entry.is_dir) {
        return 0;
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.names_only = names_only;
    ctx.line_end = line_end;
    ctx.writer = writer;
    ctx.writer_ctx = writer_ctx;
    ctx.ok = 1;
    if (!ntfs_visit_dir(&session->image, entry.record_id, list_visitor, &ctx) || !ctx.ok) {
        return -1;
    }
    if (path_out != NULL) {
        snprintf(path_out, NTFS_PATH_MAX, "%s", path);
    }
    return 1;
}

static int fs_write_file(FsSession *session, const char *arg, FsWriteFn writer,
                         void *writer_ctx, unsigned long long *size_out) {
    NtfsEntry entry;
    SpoStream stream;
    unsigned char buffer[1024];
    size_t stream_capacity;

    if (!resolve_path(session, arg, &entry, NULL) || entry.is_dir) {
        return 0;
    }
    stream_capacity = entry.size > 8192ull ? (size_t)entry.size + 1u : 8192u;
    if (!spo_stream_init(&stream, stream_capacity)) {
        return -1;
    }
    if (!ntfs_read_file(&session->image, entry.record_id, &stream)) {
        spo_stream_free(&stream);
        return -1;
    }
    while (spo_stream_available(&stream) > 0u) {
        size_t got = spo_stream_read(&stream, buffer, sizeof(buffer));
        if (!writer(writer_ctx, buffer, got)) {
            spo_stream_free(&stream);
            return -1;
        }
    }
    spo_stream_free(&stream);
    if (size_out != NULL) {
        *size_out = entry.size;
    }
    return 1;
}

static int ftp_net_init(void) {
#ifdef _WIN32
    WSADATA wsa;
    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
#else
    return 1;
#endif
}

static void ftp_net_cleanup(void) {
#ifdef _WIN32
    WSACleanup();
#endif
}

static int socket_write_fn(void *ctx, const unsigned char *data, size_t size) {
    FtpSocket sock = *(FtpSocket *)ctx;
    size_t sent = 0u;
    while (sent < size) {
#ifdef _WIN32
        int part = send(sock, (const char *)data + sent, (int)(size - sent), 0);
#else
        ssize_t part = send(sock, data + sent, size - sent, 0);
#endif
        if (part <= 0) {
            return 0;
        }
        sent += (size_t)part;
    }
    return 1;
}

static int ftp_send_reply(FtpSocket sock, int code, const char *fmt, ...) {
    char message[768];
    char line[800];
    va_list ap;
    int msg_len;
    int line_len;

    va_start(ap, fmt);
    msg_len = vsnprintf(message, sizeof(message), fmt, ap);
    va_end(ap);
    if (msg_len < 0 || (size_t)msg_len >= sizeof(message)) {
        return 0;
    }
    line_len = snprintf(line, sizeof(line), "%d %s\r\n", code, message);
    if (line_len < 0 || (size_t)line_len >= sizeof(line)) {
        return 0;
    }
    return socket_write_fn(&sock, (const unsigned char *)line, (size_t)line_len);
}

static int ftp_recv_line(FtpSocket sock, char *buffer, size_t buffer_size) {
    size_t used = 0u;
    while (used + 1u < buffer_size) {
        unsigned char ch;
#ifdef _WIN32
        int got = recv(sock, (char *)&ch, 1, 0);
#else
        ssize_t got = recv(sock, &ch, 1, 0);
#endif
        if (got <= 0) {
            return 0;
        }
        if (ch == '\n') {
            break;
        }
        if (ch != '\r') {
            buffer[used++] = (char)ch;
        }
    }
    buffer[used] = '\0';
    return 1;
}

static int ftp_open_listener(unsigned short port, FtpSocket *sock_out,
                             unsigned short *bound_port_out) {
    struct sockaddr_in addr;
    FtpSocket sock = socket(AF_INET, SOCK_STREAM, 0);
    int reuse = 1;
    socklen_t len = (socklen_t)sizeof(addr);

    if (sock == FTP_INVALID_SOCKET) {
        return 0;
    }
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (const char *)&reuse, sizeof(reuse));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(sock, 1) != 0 ||
        getsockname(sock, (struct sockaddr *)&addr, &len) != 0) {
        ftp_close_socket(sock);
        return 0;
    }
    *sock_out = sock;
    *bound_port_out = ntohs(addr.sin_port);
    return 1;
}

typedef struct FtpClient {
    FsSession *fs;
    FtpSocket control_sock;
    FtpSocket passive_listener;
    unsigned short passive_port;
    int logged_in;
} FtpClient;

static void ftp_close_passive(FtpClient *client) {
    if (client->passive_listener != FTP_INVALID_SOCKET) {
        ftp_close_socket(client->passive_listener);
        client->passive_listener = FTP_INVALID_SOCKET;
    }
    client->passive_port = 0u;
}

static int ftp_prepare_passive(FtpClient *client, int extended) {
    unsigned short port;
    ftp_close_passive(client);
    if (!ftp_open_listener(0u, &client->passive_listener, &port)) {
        return ftp_send_reply(client->control_sock, 425, "Cannot open passive listener");
    }
    client->passive_port = port;
    if (extended) {
        return ftp_send_reply(client->control_sock, 229,
                              "Entering Extended Passive Mode (|||%u|)", port);
    }
    return ftp_send_reply(client->control_sock, 227,
                          "Entering Passive Mode (127,0,0,1,%u,%u)",
                          port / 256u, port % 256u);
}

static int ftp_accept_data(FtpClient *client, FtpSocket *data_sock_out) {
    struct sockaddr_in addr;
    socklen_t len = (socklen_t)sizeof(addr);
    if (client->passive_listener == FTP_INVALID_SOCKET) {
        ftp_send_reply(client->control_sock, 425, "Use PASV or EPSV first");
        return 0;
    }
    *data_sock_out = accept(client->passive_listener, (struct sockaddr *)&addr, &len);
    ftp_close_passive(client);
    if (*data_sock_out == FTP_INVALID_SOCKET) {
        ftp_send_reply(client->control_sock, 425, "Cannot accept data connection");
        return 0;
    }
    return 1;
}

static int ftp_send_listing(FtpClient *client, const char *arg, int names_only) {
    NtfsEntry entry;
    FtpSocket data_sock;
    char path[NTFS_PATH_MAX];
    int status;

    if (!resolve_path(client->fs, arg, &entry, path) || !entry.is_dir) {
        return ftp_send_reply(client->control_sock, 550, "Path not found");
    }
    if (!ftp_accept_data(client, &data_sock)) {
        return 1;
    }
    if (!ftp_send_reply(client->control_sock, 150, "Opening data connection for listing")) {
        ftp_close_socket(data_sock);
        return 0;
    }
    status = fs_write_listing(client->fs, arg, names_only, "\r\n", socket_write_fn, &data_sock,
                              NULL);
    ftp_close_socket(data_sock);
    if (status < 0) {
        return ftp_send_reply(client->control_sock, 451, "Directory transfer failed");
    }
    return ftp_send_reply(client->control_sock, 226, "Directory send OK");
}

static int ftp_send_file(FtpClient *client, const char *arg) {
    NtfsEntry entry;
    FtpSocket data_sock;
    int status;

    if (!resolve_path(client->fs, arg, &entry, NULL) || entry.is_dir) {
        return ftp_send_reply(client->control_sock, 550, "File not found");
    }
    if (!ftp_accept_data(client, &data_sock)) {
        return 1;
    }
    if (!ftp_send_reply(client->control_sock, 150, "Opening binary mode data connection")) {
        ftp_close_socket(data_sock);
        return 0;
    }
    status = fs_write_file(client->fs, arg, socket_write_fn, &data_sock, NULL);
    ftp_close_socket(data_sock);
    if (status < 0) {
        return ftp_send_reply(client->control_sock, 451, "File transfer failed");
    }
    return ftp_send_reply(client->control_sock, 226, "Transfer complete");
}

static const char *ftp_path_arg(const char *arg) {
    if (arg == NULL || arg[0] == '\0' || arg[0] == '-') {
        return "";
    }
    return arg;
}

static int ftp_dispatch_command(FtpClient *client, char *line) {
    char *cmd;
    char *arg;
    char path[NTFS_PATH_MAX];

    trim_right(line);
    cmd = trim_left(line);
    if (cmd[0] == '\0') {
        return 1;
    }
    arg = cmd;
    while (*arg != '\0' && !isspace((unsigned char)*arg)) {
        *arg = (char)toupper((unsigned char)*arg);
        arg++;
    }
    if (*arg != '\0') {
        *arg++ = '\0';
    }
    arg = trim_left(arg);

    if (strcmp(cmd, "USER") == 0) {
        client->logged_in = 1;
        return ftp_send_reply(client->control_sock, 230, "Logged in");
    }
    if (strcmp(cmd, "PASS") == 0) {
        client->logged_in = 1;
        return ftp_send_reply(client->control_sock, 230, "Password accepted");
    }
    if (strcmp(cmd, "SYST") == 0) {
        return ftp_send_reply(client->control_sock, 215, "UNIX Type: L8");
    }
    if (strcmp(cmd, "FEAT") == 0) {
        return socket_write_fn(&client->control_sock,
                               (const unsigned char *)"211-Features\r\n PASV\r\n EPSV\r\n UTF8\r\n211 End\r\n",
                               strlen("211-Features\r\n PASV\r\n EPSV\r\n UTF8\r\n211 End\r\n"));
    }
    if (strcmp(cmd, "OPTS") == 0 || strcmp(cmd, "TYPE") == 0 || strcmp(cmd, "MODE") == 0 ||
        strcmp(cmd, "STRU") == 0 || strcmp(cmd, "NOOP") == 0) {
        return ftp_send_reply(client->control_sock, 200, "OK");
    }
    if (!client->logged_in) {
        return ftp_send_reply(client->control_sock, 530, "Login with USER first");
    }
    if (strcmp(cmd, "PWD") == 0) {
        return ftp_send_reply(client->control_sock, 257, "\"%s\" is current directory",
                              client->fs->cwd_path);
    }
    if (strcmp(cmd, "CWD") == 0) {
        if (!fs_change_directory(client->fs, ftp_path_arg(arg), path)) {
            return ftp_send_reply(client->control_sock, 550, "Failed to change directory");
        }
        return ftp_send_reply(client->control_sock, 250, "Directory changed to %s", path);
    }
    if (strcmp(cmd, "CDUP") == 0) {
        if (!fs_change_directory(client->fs, "..", path)) {
            return ftp_send_reply(client->control_sock, 550, "Failed to change directory");
        }
        return ftp_send_reply(client->control_sock, 250, "Directory changed to %s", path);
    }
    if (strcmp(cmd, "PASV") == 0) {
        return ftp_prepare_passive(client, 0);
    }
    if (strcmp(cmd, "EPSV") == 0) {
        return ftp_prepare_passive(client, 1);
    }
    if (strcmp(cmd, "LIST") == 0) {
        return ftp_send_listing(client, ftp_path_arg(arg), 0);
    }
    if (strcmp(cmd, "NLST") == 0) {
        return ftp_send_listing(client, ftp_path_arg(arg), 1);
    }
    if (strcmp(cmd, "RETR") == 0) {
        return ftp_send_file(client, ftp_path_arg(arg));
    }
    if (strcmp(cmd, "SIZE") == 0) {
        NtfsEntry entry;
        if (!resolve_path(client->fs, ftp_path_arg(arg), &entry, NULL) || entry.is_dir) {
            return ftp_send_reply(client->control_sock, 550, "File not found");
        }
        return ftp_send_reply(client->control_sock, 213, "%llu", entry.size);
    }
    if (strcmp(cmd, "QUIT") == 0) {
        ftp_send_reply(client->control_sock, 221, "bye");
        return 0;
    }
    return ftp_send_reply(client->control_sock, 502, "Command not implemented");
}

static int ftp_run_server(FsSession *session, unsigned short port) {
    FtpSocket listen_sock = FTP_INVALID_SOCKET;
    FtpSocket client_sock = FTP_INVALID_SOCKET;
    FtpClient client;
    unsigned short bound_port = 0u;
    char line[1024];
    struct sockaddr_in addr;
    socklen_t addr_len = (socklen_t)sizeof(addr);

    if (!ftp_net_init()) {
        fprintf(stderr, "Cannot initialize networking\n");
        return 5;
    }
    if (!ftp_open_listener(port, &listen_sock, &bound_port)) {
        fprintf(stderr, "Cannot open FTP control port %u\n", port);
        ftp_net_cleanup();
        return 6;
    }
    printf("FTP ready on 127.0.0.1:%u\n", bound_port);
    client_sock = accept(listen_sock, (struct sockaddr *)&addr, &addr_len);
    ftp_close_socket(listen_sock);
    if (client_sock == FTP_INVALID_SOCKET) {
        fprintf(stderr, "Cannot accept FTP client\n");
        ftp_net_cleanup();
        return 7;
    }
    memset(&client, 0, sizeof(client));
    client.fs = session;
    client.control_sock = client_sock;
    client.passive_listener = FTP_INVALID_SOCKET;
    ftp_send_reply(client.control_sock, 220, "NTFS image FTP server ready");
    while (ftp_recv_line(client.control_sock, line, sizeof(line))) {
        if (!ftp_dispatch_command(&client, line)) {
            break;
        }
    }
    ftp_close_passive(&client);
    ftp_close_socket(client.control_sock);
    ftp_net_cleanup();
    return 0;
}

static int command_pwd(const FsSession *session) {
    printf("257 ");
    print_virtual_path(session->cwd_path);
    printf("\n");
    return 1;
}

static int command_cwd(FsSession *session, const char *arg) {
    char path[NTFS_PATH_MAX];
    if (!fs_change_directory(session, arg, path)) {
        printf("550 not a directory\n");
        return 1;
    }
    printf("250 CWD ");
    print_virtual_path(path);
    printf("\n");
    return 1;
}

static int command_cdup(FsSession *session) {
    return command_cwd(session, "..");
}

static int command_list(FsSession *session, const char *arg, int names_only) {
    NtfsEntry entry;
    char path[NTFS_PATH_MAX];
    int status;
    if (!resolve_path(session, arg, &entry, path) || !entry.is_dir) {
        printf("550 path not found\n");
        return 1;
    }
    printf("150 ");
    print_virtual_path(path);
    printf("\n");
    status = fs_write_listing(session, arg, names_only, "\n", stdout_write_fn, stdout, NULL);
    if (status < 0) {
        printf("451 directory read error\n");
        return 1;
    }
    printf("226 list complete\n");
    return 1;
}

static int command_retr(FsSession *session, const char *arg) {
    NtfsEntry entry;
    int status;
    if (!resolve_path(session, arg, &entry, NULL) || entry.is_dir) {
        printf("550 file not found\n");
        return 1;
    }
    printf("150 %s\n", arg);
    status = fs_write_file(session, arg, stdout_write_fn, stdout, NULL);
    if (status < 0) {
        printf("451 read error\n");
        return 1;
    }
    printf("\n226 transfer complete\n");
    return 1;
}

static int dispatch_command(FsSession *session, char *line) {
    char *cmd;
    char *arg;

    trim_right(line);
    cmd = trim_left(line);
    if (cmd[0] == '\0') {
        return 1;
    }
    arg = cmd;
    while (*arg != '\0' && !isspace((unsigned char)*arg)) {
        *arg = (char)toupper((unsigned char)*arg);
        arg++;
    }
    if (*arg != '\0') {
        *arg++ = '\0';
    }
    arg = trim_left(arg);

    if (strcmp(cmd, "PWD") == 0) {
        return command_pwd(session);
    }
    if (strcmp(cmd, "CWD") == 0) {
        return command_cwd(session, arg);
    }
    if (strcmp(cmd, "CDUP") == 0) {
        return command_cdup(session);
    }
    if (strcmp(cmd, "LIST") == 0) {
        return command_list(session, arg, 0);
    }
    if (strcmp(cmd, "NLST") == 0) {
        return command_list(session, arg, 1);
    }
    if (strcmp(cmd, "RETR") == 0) {
        return command_retr(session, arg);
    }
    if (strcmp(cmd, "QUIT") == 0) {
        printf("221 bye\n");
        return 0;
    }
    printf("500 unknown command\n");
    return 1;
}

static int run_commands(FsSession *session, FILE *input, int echo) {
    char line[1024];
    while (fgets(line, sizeof(line), input) != NULL) {
        if (echo) {
            printf("> %s", line);
        }
        if (!dispatch_command(session, line)) {
            return 1;
        }
    }
    return 1;
}

static void usage(const char *prog) {
    printf("Usage: %s [--image FILE] [--script FILE]\n", prog);
    printf("       %s [--image FILE] --ftp-port PORT\n", prog);
    printf("       %s --make-image FILE [--source-root DIR]\n", prog);
}

int main(int argc, char **argv) {
    const char *image_path = "task3_sample.ntfs";
    const char *script_path = NULL;
    const char *make_image_path = NULL;
    const char *source_root = "..";
    unsigned short ftp_port = 0u;
    FsSession session;
    int i;

    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--image") == 0 && i + 1 < argc) {
            image_path = argv[++i];
        } else if (strcmp(argv[i], "--script") == 0 && i + 1 < argc) {
            script_path = argv[++i];
        } else if (strcmp(argv[i], "--ftp-port") == 0 && i + 1 < argc) {
            ftp_port = (unsigned short)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--make-image") == 0 && i + 1 < argc) {
            make_image_path = argv[++i];
        } else if (strcmp(argv[i], "--source-root") == 0 && i + 1 < argc) {
            source_root = argv[++i];
        } else {
            usage(argv[0]);
            return 1;
        }
    }
    if (make_image_path != NULL) {
        if (!ntfs_build_sample_image(make_image_path, source_root)) {
            fprintf(stderr, "Cannot create NTFS sample image '%s'\n", make_image_path);
            return 2;
        }
        printf("created %s\n", make_image_path);
        return 0;
    }
    memset(&session, 0, sizeof(session));
    if (!ntfs_open(&session.image, image_path)) {
        fprintf(stderr, "Cannot open supported NTFS image '%s'\n", image_path);
        return 3;
    }
    session.cwd_record = session.image.root_record;
    strcpy(session.cwd_path, "/");
    if (ftp_port != 0u) {
        int rc = ftp_run_server(&session, ftp_port);
        ntfs_close(&session.image);
        return rc;
    }
    if (script_path != NULL) {
        FILE *script = fopen(script_path, "r");
        if (script == NULL) {
            fprintf(stderr, "Cannot open script '%s'\n", script_path);
            ntfs_close(&session.image);
            return 4;
        }
        run_commands(&session, script, 0);
        fclose(script);
    } else {
        printf("Image: %s\n", image_path);
        run_commands(&session, stdin, 1);
    }
    ntfs_close(&session.image);
    return 0;
}
