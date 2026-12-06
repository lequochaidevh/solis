

mkdir -p build/plugins

g++ -std=c++17 -pthread -fPIC -shared -fvisibility=hidden -I./include ./plugins/core-elements/identity.cpp -o build/plugins/libsolis_identity.so

g++ -std=c++17 -pthread -fPIC -shared -fvisibility=hidden -I./include ./plugins/core-elements/timer_src.cpp -o build/plugins/libsolis_timer_src.so

g++ -std=c++17 -pthread -fPIC -shared -fvisibility=hidden -I./include ./plugins/core-elements/queue.cpp -o build/plugins/libsolis_queue.so

g++ -std=c++17 -pthread -fPIC -shared -fvisibility=hidden -I./include ./plugins/core-elements/console_sink.cpp -o build/plugins/libsolis_console_sink.so

g++ -std=c++17 -pthread -I./include -I./ ./tools/solis-inspect/main.cpp -ldl -o build/solis-inspect

g++ -std=c++17 -pthread -I./include -I./ ./tools/solis-launch/main.cpp -ldl -o build/solis-launch

./build/solis-inspect

./build/solis-launch timer-src interval_ms=300 message=SOLIS_OK ! queue ! identity ! console-sink
