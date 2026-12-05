#include <zmq.hpp>
#include <iostream>
#include <map>
#include <sstream>
#include <string>

int main(int argc, char **argv) {
    if (argc != 3) return 1;
    try {
        zmq::context_t context(1);
        zmq::socket_t socket(context, zmq::socket_type::dealer);
        socket.set(zmq::sockopt::routing_id, argv[2]); // Адрес этого воркера в ZeroMQ
        socket.set(zmq::sockopt::linger, 0);
        socket.set(zmq::sockopt::sndtimeo, 500);
        socket.connect(argv[1]);
        if (!socket.send(zmq::str_buffer("hello"), zmq::send_flags::none)) return 1; // Контроллер узнаёт, что воркер готов

        std::map<std::string, int> values; // У каждого процесса свой словарь
        zmq::message_t message;
        while (socket.recv(message, zmq::recv_flags::none)) {
            std::istringstream input(message.to_string());
            std::string action, key, extra;
            unsigned long long request;
            if (!(input >> request >> action)) continue;
            if (action == "stop") return 0;

            std::string reply = std::to_string(request); // Контроллер найдёт запрос по этому номеру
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