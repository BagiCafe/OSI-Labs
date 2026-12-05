#include <zmq.hpp>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstdio>
#include <deque>
#include <exception>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <cerrno>
#include <utility>
#include <vector>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
using Clock = std::chrono::steady_clock;
using Token = unsigned long long;
constexpr auto timeout = std::chrono::milliseconds(1500);

struct Node {
    pid_t pid;
    std::string route;
    int parent;
    bool ready = false;
    bool removing = false;
    Clock::time_point deadline;
};

struct Request {
    int id;
    Clock::time_point deadline;
};

struct Probe {
    std::set<int> waiting, unavailable;
    Clock::time_point deadline;
};

volatile std::sig_atomic_t interrupted = 0;
void interrupt(int) { interrupted = 1; }

bool send(zmq::socket_t &socket, const std::string &route, const std::string &message) {
    try {
        if (!socket.send(zmq::buffer(route),
                         zmq::send_flags::sndmore | zmq::send_flags::dontwait)) // Первый кадр — адрес, дальше пойдёт команда
            return false;
        return socket.send(zmq::buffer(message), zmq::send_flags::dontwait).has_value();
    } catch (const zmq::error_t &error) {
        if (error.num() == EHOSTUNREACH || error.num() == EAGAIN) return false;
        throw;
    }
}

bool valid_key(const std::string &key) {
    const std::string letters =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    return !key.empty() && key.find_first_not_of(letters) == std::string::npos;
}

void exec_error(int id, const char *reason) {
    std::cout << "Error:" << id << ": " << reason << '\n';
}

struct Children {
    std::string directory;
    std::map<int, Node> nodes;

    std::string socket_path(const std::string &route) const {
        return directory + "/" + route + ".sock";
    }

    bool available(int id, bool waiting_for_reply = false) const {
        // До узла можно добраться, только если живы все его предки
        while (id != -1) {
            auto it = nodes.find(id);
            if (it == nodes.end() || it->second.pid <= 0 || !it->second.ready)
                return false;
            if (it->second.removing && !waiting_for_reply) return false;
            id = it->second.parent;
        }
        return true;
    }

    void reap(Node &node, int signal) const {
        if (node.pid > 0) {
            kill(node.pid, signal);
            if (signal == SIGTERM) kill(node.pid, SIGCONT);
            while (waitpid(node.pid, nullptr, 0) < 0 && errno == EINTR) {}
            node.pid = -1;
        }
        unlink(socket_path(node.route).c_str());
    }

    void erase_branch(int root) {
        std::vector<int> branch;
        for (const auto &[id, node] : nodes) {
            int ancestor = id;
            while (ancestor != -1 && ancestor != root)
                ancestor = nodes.at(ancestor).parent;
            if (ancestor == root) branch.push_back(id);
        }
        // При штатном remove закрываем всю ветку, включая потомков
        for (int id : branch) {
            reap(nodes.at(id), SIGTERM);
            nodes.erase(id);
        }
    }

    ~Children() {
        for (const auto &[id, node] : nodes)
            if (node.pid > 0) {
                kill(node.pid, SIGTERM);
                kill(node.pid, SIGCONT);
            }
        for (auto &[id, node] : nodes) {
            if (node.pid > 0)
                while (waitpid(node.pid, nullptr, 0) < 0 && errno == EINTR) {}
            unlink(socket_path(node.route).c_str());
        }
    }
};

int main(int argc, char **argv) {
    std::cout << std::unitbuf;
    std::signal(SIGINT, interrupt);
    std::signal(SIGTERM, interrupt);
    char directory[] = "/tmp/osi678-XXXXXX";
    if (!mkdtemp(directory)) { // Уникальная папка для IPC-сокета
        perror("mkdtemp");
        return 1;
    }
    std::string file = std::string(directory) + "/queue.sock";
    std::string endpoint = "ipc://" + file;
    int result = 0;
    try {
        std::string worker = argc > 1 ? argv[1] :
            (std::filesystem::absolute(argv[0]).parent_path() / "worker").string();
        zmq::context_t context(1);
        zmq::socket_t router(context, zmq::socket_type::router);
        router.set(zmq::sockopt::router_mandatory, 1);
        router.set(zmq::sockopt::linger, 0);
        router.bind(endpoint);

        Children children{directory, {}};
        auto &nodes = children.nodes;
        std::map<Token, Request> requests;
        std::map<Token, Probe> probes;
        std::deque<std::string> lines;
        std::string input_buffer;
        bool input_open = true;
        Token next = 0;

        auto send_to = [&](int id, std::string message) {
            if (!children.available(id)) return false;
            const Node *node = &nodes.at(id);
            // Каждый воркер снимает свой следующий адрес и передаёт остаток дальше
            while (node->parent != -1) {
                message = "@" + node->route + " " + message;
                node = &nodes.at(node->parent);
            }
            return send(router, node->route, message);
        };

        auto command = [&](const std::string &line) {
            std::istringstream input(line);
            std::string action, extra;
            int id;
            if (!(input >> action)) return;
            if (action == "pingall" && !(input >> extra)) {
                Token token = ++next;
                Probe probe{{}, {}, Clock::now() + timeout};
                for (const auto &[key, node] : nodes) {
                    if (send_to(key, std::to_string(token) + " ping"))
                        probe.waiting.insert(key);
                    else
                        probe.unavailable.insert(key);
                }
                probes.emplace(token, std::move(probe));
                return;
            }
            if (!(input >> id)) {
                std::cout << "Error: Invalid command\n";
                return;
            }
            auto it = nodes.find(id);
            if (action == "create") {
                int parent = -1;
                input >> std::ws;
                if (id == -1 || (!input.eof() && (!(input >> parent) || input >> extra))) {
                    std::cout << "Error: Invalid command\n";
                    return;
                }
                if (it != nodes.end()) {
                    std::cout << "Error: Already exists\n";
                    return;
                }
                if (parent != -1 && nodes.find(parent) == nodes.end()) {
                    std::cout << "Error: Parent not found\n";
                    return;
                }
                if (!children.available(parent)) {
                    std::cout << "Error: Parent is unavailable\n";
                    return;
                }
                std::string route = std::to_string(id) + "-" + std::to_string(++next);
                std::string upstream = parent == -1 ? endpoint :
                    "ipc://" + children.socket_path(nodes.at(parent).route);
                std::string downstream = "ipc://" + children.socket_path(route);
                char *args[] = {worker.data(), upstream.data(), route.data(), downstream.data(), nullptr};
                pid_t pid;
                if (posix_spawn(&pid, worker.c_str(), nullptr, nullptr, args, environ)) { // Запускаем worker, получаем PID
                    std::cout << "Error: Cannot start worker\n";
                    return;
                }
                nodes.emplace(id, Node{pid, route, parent, false, false, Clock::now() + timeout});
            } else if (action == "remove" && !(input >> extra)) {
                if (it == nodes.end()) {
                    std::cout << "Error: Not found\n";
                    return;
                }
                auto &node = it->second;
                if (!send_to(id, std::to_string(++next) + " stop")) {
                    std::cout << "Error: Node is unavailable\n";
                    return;
                }
                node.removing = true;
                node.deadline = Clock::now() + timeout;
            } else if (action == "exec") {
                if (it == nodes.end()) {
                    exec_error(id, "Not found");
                    return;
                }
                std::string key, payload;
                if (!(input >> key) || !valid_key(key)) {
                    exec_error(id, "Invalid key");
                    return;
                }
                input >> std::ws;
                if (input.eof()) {
                    payload = "get " + key;
                } else {
                    int value;
                    if (!(input >> value) || input >> extra) {
                        exec_error(id, "Invalid value");
                        return;
                    }
                    payload = "set " + key + " " + std::to_string(value);
                }
                Token token = ++next;
                if (!send_to(id, std::to_string(token) + " " + payload)) {
                    exec_error(id, "Node is unavailable");
                    return;
                }
                requests.emplace(token, Request{id, Clock::now() + timeout}); // Ждём ответ в цикле событий
            } else {
                std::cout << "Error: Invalid command\n";
            }
        };

        while (!interrupted) {
            auto now = Clock::now();
            bool starting = false, removing = false;
            for (auto it = nodes.begin(); it != nodes.end();) {
                auto &[id, node] = *it;
                if (node.pid <= 0) { ++it; continue; }
                int status = 0;
                pid_t exited = waitpid(node.pid, &status, WNOHANG); // Проверяем завершение без ожидания
                if (exited == node.pid) {
                    if (node.removing && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
                        std::cout << "Ok\n";
                        int removed_id = id;
                        node.pid = -1;
                        children.erase_branch(removed_id);
                        it = nodes.upper_bound(removed_id);
                        continue;
                    }
                    if (!node.ready) {
                        std::cout << "Error: Worker did not start\n";
                        unlink(children.socket_path(node.route).c_str());
                        it = nodes.erase(it);
                        continue;
                    }
                    if (node.removing) std::cout << "Error: Node is unavailable\n";
                    node.pid = -1; // ID остаётся в списке для pingall
                    unlink(children.socket_path(node.route).c_str());
                } else if ((!node.ready || node.removing) && now >= node.deadline) {
                    children.reap(node, SIGKILL);
                    if (node.removing) {
                        std::cout << "Error: Node is unavailable\n";
                    } else {
                        std::cout << (node.parent == -1 ? "Error: Worker did not start\n"
                                                        : "Error: Parent is unavailable\n");
                        it = nodes.erase(it);
                        continue;
                    }
                }
                starting |= !node.ready;
                removing |= node.removing && node.pid > 0;
                ++it;
            }

            for (auto it = requests.begin(); it != requests.end();) {
                if (now < it->second.deadline && children.available(it->second.id, true)) {
                    ++it;
                    continue;
                }
                exec_error(it->second.id, "Node is unavailable");
                it = requests.erase(it);
            }
            for (auto it = probes.begin(); it != probes.end();) {
                auto &probe = it->second;
                for (auto waiting = probe.waiting.begin(); waiting != probe.waiting.end();) {
                    if (children.available(*waiting, true)) {
                        ++waiting;
                    } else {
                        probe.unavailable.insert(*waiting);
                        waiting = probe.waiting.erase(waiting);
                    }
                }
                if (!probe.waiting.empty() && now < probe.deadline) { ++it; continue; }
                probe.unavailable.merge(probe.waiting); // Эти узлы не ответили в срок
                std::cout << "Ok: ";
                if (probe.unavailable.empty()) std::cout << -1;
                bool first = true;
                for (int id : probe.unavailable) {
                    if (!first) std::cout << ';';
                    std::cout << id;
                    first = false;
                }
                std::cout << '\n';
                it = probes.erase(it);
            }

            if (!starting && !lines.empty()) {
                std::string line = std::move(lines.front());
                lines.pop_front();
                command(line);
            } else if (!input_open && lines.empty() && !starting && !removing &&
                       requests.empty() && probes.empty()) {
                break;
            }

            zmq_pollitem_t items[] = { // Следим за вводом и ответами воркеров
                {router.handle(), 0, ZMQ_POLLIN, 0},
                {nullptr, STDIN_FILENO, static_cast<short>(input_open ? ZMQ_POLLIN : 0), 0}
            };
            int ready = zmq_poll(items, 2, !starting && !lines.empty() ? 0 : 30);
            if (ready < 0) {
                if (errno == EINTR) continue;
                throw zmq::error_t();
            }
            if (items[1].revents & (ZMQ_POLLIN | ZMQ_POLLERR)) {
                char buffer[4096];
                ssize_t size = read(STDIN_FILENO, buffer, sizeof(buffer));
                if (size > 0) {
                    input_buffer.append(buffer, size);
                    std::size_t end;
                    while ((end = input_buffer.find('\n')) != std::string::npos) {
                        lines.push_back(input_buffer.substr(0, end));
                        input_buffer.erase(0, end + 1);
                    }
                } else if (size == 0 || errno != EINTR) {
                    input_open = false;
                    if (!input_buffer.empty()) lines.push_back(std::move(input_buffer));
                }
            }
            if (!(items[0].revents & ZMQ_POLLIN)) continue;
            zmq::message_t identity, data;
            if (!router.recv(identity) || !router.recv(data)) continue;
            std::string packet = data.to_string();
            auto separator = packet.find(' ');
            if (separator == std::string::npos) continue;
            // Ответ содержит адрес исходного воркера, даже если его переслали предки
            std::string route = packet.substr(0, separator);
            std::istringstream route_input(route);
            int id;
            if (!(route_input >> id)) continue;
            auto node = nodes.find(id);
            if (node == nodes.end() || node->second.route != route) continue;

            std::string body = packet.substr(separator + 1);
            if (body == "hello" && !node->second.ready) { // Воркер подключился и готов
                node->second.ready = true;
                std::cout << "Ok: " << node->second.pid << '\n';
                continue;
            }
            std::istringstream reply(body);
            Token token;
            if (!(reply >> token)) continue;
            if (auto request = requests.find(token);
                request != requests.end() && request->second.id == node->first) {
                std::string value;
                std::getline(reply, value);
                std::cout << "Ok:" << node->first;
                if (!value.empty()) std::cout << ':' << value;
                std::cout << '\n';
                requests.erase(request);
            } else if (auto probe = probes.find(token); probe != probes.end()) {
                probe->second.waiting.erase(node->first);
            }
        }
    } catch (const std::exception &error) {
        std::cerr << "Error: " << error.what() << '\n';
        result = 1;
    }
    unlink(file.c_str());
    rmdir(directory);
    return result;
}
