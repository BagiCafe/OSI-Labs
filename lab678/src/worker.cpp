#include <zmq.hpp>
#include <cerrno>
#include <iostream>
#include <map>
#include <sstream>
#include <string>

int main(int argc, char **argv) {
    if (argc != 4) return 1;
    try {
        zmq::context_t context(1);
        zmq::socket_t socket(context, zmq::socket_type::dealer);
        socket.set(zmq::sockopt::routing_id, argv[2]); // Адрес этого воркера в ZeroMQ
        socket.set(zmq::sockopt::linger, 0);
        socket.set(zmq::sockopt::sndtimeo, 500);
        socket.connect(argv[1]); // Подключаемся к сокету родителя
        zmq::socket_t children(context, zmq::socket_type::router);
        children.set(zmq::sockopt::router_mandatory, 1);
        children.set(zmq::sockopt::linger, 0);
        children.bind(argv[3]); // Сюда подключаются дочерние узлы
        const std::string source = std::string(argv[2]) + " ";
        if (!socket.send(zmq::buffer(source + "hello"), zmq::send_flags::none)) return 1;

        std::map<std::string, int> values; // У каждого процесса свой словарь
        while (true) {
            zmq_pollitem_t items[] = {
                {socket.handle(), 0, ZMQ_POLLIN, 0},
                {children.handle(), 0, ZMQ_POLLIN, 0}
            };
            if (zmq_poll(items, 2, -1) < 0) {
                if (errno == EINTR) continue;
                throw zmq::error_t();
            }
            if (items[1].revents & ZMQ_POLLIN) {
                zmq::message_t identity, reply;
                // Ответ ребёнка пересылаем родителю вместе с адресом отправителя
                if (children.recv(identity) && children.recv(reply))
                    if (!socket.send(reply, zmq::send_flags::none)) return 1;
            }
            if (!(items[0].revents & ZMQ_POLLIN)) continue;
            zmq::message_t message;
            if (!socket.recv(message)) continue;
            std::string body = message.to_string();
            if (!body.empty() && body.front() == '@') {
                auto split = body.find(' ');
                if (split == std::string::npos) continue;
                std::string route = body.substr(1, split - 1);
                // Префикс @ означает, что команду надо отправить дальше по ветке
                try {
                    if (children.send(zmq::buffer(route),
                                      zmq::send_flags::sndmore | zmq::send_flags::dontwait))
                        (void)children.send(zmq::buffer(body.substr(split + 1)),
                                            zmq::send_flags::dontwait);
                } catch (const zmq::error_t &error) {
                    if (error.num() != EHOSTUNREACH && error.num() != EAGAIN) throw;
                }
                continue;
            }
            std::istringstream input(body);
            std::string action, key, extra;
            unsigned long long request;
            if (!(input >> request >> action)) continue;
            if (action == "stop") return 0;

            std::string reply = source + std::to_string(request); // Адрес воркера и номер запроса
            if (action == "ping") {
                reply += " pong";
            } else if (action == "get" && input >> key) {
                auto it = values.find(key);
                reply += it == values.end() ? " '" + key + "' not found"
                                           : " " + std::to_string(it->second);
            } else if (action == "set" && input >> key) {
                int value;
                if (!(input >> value) || input >> extra) continue;
                values[key] = value;
            } else {
                continue;
            }
            if (!socket.send(zmq::buffer(reply), zmq::send_flags::none)) return 1;
        }
    } catch (const zmq::error_t &error) {
        std::cerr << "worker: " << error.what() << '\n';
        return 1;
    }
}