# Include this file from your existing CMakeLists.txt (after find_package(Threads REQUIRED)).
# The standalone CMakeLists.txt includes it automatically.
find_package(PkgConfig REQUIRED)
pkg_check_modules(JSONC REQUIRED IMPORTED_TARGET json-c>=0.15)
set(GATEWAY_DIR "${CMAKE_CURRENT_LIST_DIR}/..")
add_library(gateway_core STATIC
    ${GATEWAY_DIR}/src/net/Buffer.cpp ${GATEWAY_DIR}/src/net/Channel.cpp
    ${GATEWAY_DIR}/src/net/Connection.cpp ${GATEWAY_DIR}/src/net/EventLoop.cpp
    ${GATEWAY_DIR}/src/net/TimerQueue.cpp ${GATEWAY_DIR}/src/net/Connector.cpp
    ${GATEWAY_DIR}/src/net/TcpClient.cpp ${GATEWAY_DIR}/src/http/HttpFields.cpp
    ${GATEWAY_DIR}/src/http/HttpRequest.cpp ${GATEWAY_DIR}/src/http/HttpResponseParser.cpp
    ${GATEWAY_DIR}/src/gateway/UpstreamClient.cpp ${GATEWAY_DIR}/src/gateway/ProxySession.cpp
    ${GATEWAY_DIR}/src/gateway/HttpProxyServer.cpp
    ${GATEWAY_DIR}/src/gateway/RouteTable.cpp ${GATEWAY_DIR}/src/gateway/LoadBalancer.cpp
    ${GATEWAY_DIR}/src/gateway/UpstreamCluster.cpp ${GATEWAY_DIR}/src/gateway/GatewayConfig.cpp
    ${GATEWAY_DIR}/src/gateway/HealthChecker.cpp ${GATEWAY_DIR}/src/gateway/Metrics.cpp
    ${GATEWAY_DIR}/src/gateway/AccessLogger.cpp ${GATEWAY_DIR}/src/gateway/MetricsServer.cpp)
target_include_directories(gateway_core PUBLIC
    ${GATEWAY_DIR}/src/net
    ${GATEWAY_DIR}/src/http
    ${GATEWAY_DIR}/src/gateway
    ${GATEWAY_DIR}/src/base
    ${GATEWAY_DIR}/src/proxy)
target_compile_features(gateway_core PUBLIC cxx_std_17)
target_link_libraries(gateway_core PUBLIC Threads::Threads PRIVATE PkgConfig::JSONC)
target_compile_options(gateway_core PRIVATE -Wall -Wextra -Wpedantic)
if(ENABLE_SANITIZERS)
    target_compile_options(gateway_core PUBLIC -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie)
    target_link_options(gateway_core PUBLIC -fsanitize=address,undefined -no-pie)
endif()
add_executable(gateway ${GATEWAY_DIR}/app/proxy_main.cpp)
target_link_libraries(gateway PRIVATE gateway_core)
target_compile_options(gateway PRIVATE -Wall -Wextra -Wpedantic)
if(BUILD_TESTING)
    add_executable(routing_test ${GATEWAY_DIR}/tests/routing_test.cpp)
    target_link_libraries(routing_test PRIVATE gateway_core)
    add_test(NAME routing_test COMMAND routing_test)
    add_executable(http_parser_test ${GATEWAY_DIR}/tests/http_parser_test.cpp)
    target_link_libraries(http_parser_test PRIVATE gateway_core)
    add_test(NAME http_parser_test COMMAND http_parser_test)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME gateway_integration COMMAND ${Python3_EXECUTABLE} ${GATEWAY_DIR}/tests/gateway_integration.py $<TARGET_FILE:gateway>)
        add_test(NAME routing_integration COMMAND ${Python3_EXECUTABLE} ${GATEWAY_DIR}/tests/routing_integration.py $<TARGET_FILE:gateway>)
        set_tests_properties(gateway_integration routing_integration PROPERTIES TIMEOUT 90)
    endif()
endif()
if(BUILD_TESTING)
    add_executable(governance_test ${GATEWAY_DIR}/tests/governance_test.cpp)
    target_link_libraries(governance_test PRIVATE gateway_core)
    add_test(NAME governance_test COMMAND governance_test)
    if(Python3_Interpreter_FOUND)
        add_test(NAME reliability_integration COMMAND ${Python3_EXECUTABLE} ${GATEWAY_DIR}/tests/reliability_integration.py $<TARGET_FILE:gateway>)
        set_tests_properties(reliability_integration PROPERTIES TIMEOUT 60)
    endif()
endif()

# Stage 5: regression tests for the fast send path and configurable admission cap.
if(BUILD_TESTING)
    add_executable(connection_fastpath_test ${GATEWAY_DIR}/tests/connection_fastpath_test.cpp)
    target_link_libraries(connection_fastpath_test PRIVATE gateway_core)
    add_test(NAME connection_fastpath_test COMMAND connection_fastpath_test)
    set_tests_properties(connection_fastpath_test PROPERTIES TIMEOUT 10)
    if(Python3_Interpreter_FOUND)
        add_test(NAME capacity_integration COMMAND ${Python3_EXECUTABLE} ${GATEWAY_DIR}/tests/capacity_integration.py $<TARGET_FILE:gateway>)
        set_tests_properties(capacity_integration PROPERTIES TIMEOUT 20)
    endif()
endif()
