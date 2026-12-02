#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

// Коды возврата
enum ExitCode {
    EXIT_OK          = 0,  // успех
    EXIT_USAGE       = 1,  // неверное число аргументов
    EXIT_BAD_ARG     = 2,  // неверное значение аргумента
    EXIT_SOCKET_FAIL = 3,  // ошибка socket()
    EXIT_BIND_FAIL   = 4,  // ошибка bind()
    EXIT_INTERNAL    = 5   // прочие ошибки
};

static void print_usage(const char* prog) {
    std::cerr << "Использование: " << prog
              << " <domain> <type> <ip> <port> [--bind]\n"
              << "  domain : AF_INET | AF_INET6\n"
              << "  type   : SOCK_STREAM | SOCK_DGRAM | SOCK_RAW\n"
              << "  ip     : IP-адрес (например 127.0.0.1 или ::1)\n"
              << "  port   : число 0..65535\n"
              << "  --bind : выполнить bind() для сокета\n";
}

static void print_errno(const char* what) {
    std::cerr << "Ошибка: " << what << ": " << std::strerror(errno)
              << " (errno=" << errno << ")\n";
}

// Разбор домена
static bool parse_domain(const std::string& s, int& domain) {
    if (s == "AF_INET")  { domain = AF_INET;  return true; }
    if (s == "AF_INET6") { domain = AF_INET6; return true; }
    return false;
}

// Разбор типа сокета
static bool parse_type(const std::string& s, int& type) {
    if (s == "SOCK_STREAM") { type = SOCK_STREAM; return true; }
    if (s == "SOCK_DGRAM")  { type = SOCK_DGRAM;  return true; }
    if (s == "SOCK_RAW")    { type = SOCK_RAW;    return true; }
    return false;
}

// Разбор порта (цифры от 0 до 65535)
static bool parse_port(const std::string& s, uint16_t& port) {
    if (s.empty()) {
        std::cerr << "Ошибка: порт не задан\n";
        return false;
    }
    for (char c : s) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            std::cerr << "Ошибка: порт '" << s
                      << "' не является неотрицательным целым числом\n";
            return false;
        }
    }
    // Отсечение строки из цифр до strtol для избежания переполнения
    if (s.size() > 9) {
        std::cerr << "Ошибка: порт '" << s << "' вне диапазона 0..65535\n";
        return false;
    }
    long v = std::strtol(s.c_str(), nullptr, 10);
    if (v < 0 || v > 65535) {
        std::cerr << "Ошибка: порт " << v << " вне диапазона 0..65535\n";
        return false;
    }
    port = static_cast<uint16_t>(v);
    return true;
}

// Строковое имя типа сокета
static const char* type_name(int type) {
    switch (type) {
        case SOCK_STREAM: return "SOCK_STREAM (TCP)";
        case SOCK_DGRAM:  return "SOCK_DGRAM (UDP)";
        case SOCK_RAW:    return "SOCK_RAW";
        default:          return "UNKNOWN";
    }
}

// Печать адреса из sockaddr_storage
static void print_address(const sockaddr_storage& ss) {
    char buf[INET6_ADDRSTRLEN] = {0};
    if (ss.ss_family == AF_INET) {
        const sockaddr_in* a = reinterpret_cast<const sockaddr_in*>(&ss);
        inet_ntop(AF_INET, &a->sin_addr, buf, sizeof(buf));
        std::cout << "  Семейство : AF_INET\n"
                  << "  IP        : " << buf << "\n"
                  << "  Порт      : " << ntohs(a->sin_port)
                  << " (в сетевом порядке байт: 0x" << std::hex << a->sin_port
                  << std::dec << ")\n";
    } else if (ss.ss_family == AF_INET6) {
        const sockaddr_in6* a = reinterpret_cast<const sockaddr_in6*>(&ss);
        inet_ntop(AF_INET6, &a->sin6_addr, buf, sizeof(buf));
        std::cout << "  Семейство : AF_INET6\n"
                  << "  IP        : " << buf << "\n"
                  << "  Порт      : " << ntohs(a->sin6_port) << "\n";
    }
}

int main(int argc, char* argv[]) {
    // 1. Проверка аргументов
    if (argc != 5 && argc != 6) {
        std::cerr << "Ошибка: неверное количество аргументов\n";
        print_usage(argv[0]);
        return EXIT_USAGE;
    }

    bool do_bind = false;
    if (argc == 6) {
        if (std::string(argv[5]) == "--bind") {
            do_bind = true;
        } else {
            std::cerr << "Ошибка: неизвестный флаг '" << argv[5]
                      << "' (ожидается --bind)\n";
            print_usage(argv[0]);
            return EXIT_USAGE;
        }
    }

    const std::string domain_str = argv[1];
    const std::string type_str   = argv[2];
    const std::string ip_str     = argv[3];
    const std::string port_str   = argv[4];

    int domain = 0;
    int type   = 0;
    uint16_t port = 0;

    if (!parse_domain(domain_str, domain)) {
        std::cerr << "Ошибка: неверный домен '" << domain_str
                  << "' (допустимо: AF_INET, AF_INET6)\n";
        return EXIT_BAD_ARG;
    }
    if (!parse_type(type_str, type)) {
        std::cerr << "Ошибка: неверный тип сокета '" << type_str
                  << "' (допустимо: SOCK_STREAM, SOCK_DGRAM, SOCK_RAW)\n";
        return EXIT_BAD_ARG;
    }
    if (!parse_port(port_str, port)) {
        return EXIT_BAD_ARG;
    }

    // 2. Заполнение структуры адреса
    sockaddr_storage addr;
    std::memset(&addr, 0, sizeof(addr));
    socklen_t addr_len = 0;

    if (domain == AF_INET) {
        sockaddr_in* a = reinterpret_cast<sockaddr_in*>(&addr);
        a->sin_family = AF_INET;
        a->sin_port   = htons(port);
        int rc = inet_pton(AF_INET, ip_str.c_str(), &a->sin_addr);
        if (rc == 0) {
            std::cerr << "Ошибка: '" << ip_str
                      << "' не является корректным IPv4-адресом\n";
            return EXIT_BAD_ARG;
        } else if (rc < 0) {
            print_errno("inet_pton");
            return EXIT_INTERNAL;
        }
        addr_len = sizeof(sockaddr_in);
    } else { // AF_INET6
        sockaddr_in6* a = reinterpret_cast<sockaddr_in6*>(&addr);
        a->sin6_family = AF_INET6;
        a->sin6_port   = htons(port);
        int rc = inet_pton(AF_INET6, ip_str.c_str(), &a->sin6_addr);
        if (rc == 0) {
            std::cerr << "Ошибка: '" << ip_str
                      << "' не является корректным IPv6-адресом\n";
            return EXIT_BAD_ARG;
        } else if (rc < 0) {
            print_errno("inet_pton");
            return EXIT_INTERNAL;
        }
        addr_len = sizeof(sockaddr_in6);
    }

    // 3. Создание сокета
    int fd = socket(domain, type, 0);
    if (fd < 0) {
        print_errno("socket()");
        return EXIT_SOCKET_FAIL;
    }

    std::cout << "Сокет создан успешно\n"
              << "  Дескриптор: " << fd << "\n"
              << "  Домен     : " << (domain == AF_INET ? "AF_INET" : "AF_INET6") << "\n"
              << "  Тип       : " << type_name(type) << "\n";

    std::cout << "Заполненный адрес:\n";
    print_address(addr);

    // 4. bind() при наличии флага
    int result = EXIT_OK;
    if (do_bind) {
        if (bind(fd, reinterpret_cast<sockaddr*>(&addr), addr_len) < 0) {
            print_errno("bind()");
            result = EXIT_BIND_FAIL;
        } else {
            std::cout << "bind() выполнен успешно\n";

            // Фактический локальный адрес
            sockaddr_storage local;
            std::memset(&local, 0, sizeof(local));
            socklen_t llen = sizeof(local);
            if (getsockname(fd, reinterpret_cast<sockaddr*>(&local), &llen) < 0) {
                print_errno("getsockname()");
            } else {
                std::cout << "Локальный адрес сокета (getsockname):\n";
                print_address(local);
            }
        }
    } else {
        std::cout << "Флаг --bind не указан, bind() не вызывался\n";
    }

    // 5. Закрытие сокета
    if (close(fd) < 0) {
        print_errno("close()");
        if (result == EXIT_OK) result = EXIT_INTERNAL;
    } else {
        std::cout << "Сокет " << fd << " закрыт\n";
    }

    return result;
}