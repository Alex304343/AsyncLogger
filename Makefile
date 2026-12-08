.PHONY: help clean test-all \
	build-debug build-release \
	build-sandbox-debug build-sandbox-release \
	build-test-debug build-test-release build-test-asan build-test-tsan \
	run-sandbox-debug run-sandbox-release \
	run-test-debug run-test-release run-test-asan run-test-tsan

help:
	@echo "Доступные цели:"
	@echo "  make build-debug          - Собрать библиотеку (Debug, WERROR=ON)"
	@echo "  make build-release        - Собрать библиотеку (Release)"
	@echo "  make run-sandbox-debug    - Собрать и запустить sandbox (Debug)"
	@echo "  make run-sandbox-release  - Собрать и запустить sandbox (Release)"
	@echo "  make run-test-debug       - Собрать и прогнать тесты (Debug)"
	@echo "  make run-test-release     - Собрать и прогнать тесты (Release)"
	@echo "  make run-test-asan        - Собрать и прогнать тесты (ASan + UBSan)"
	@echo "  make run-test-tsan        - Собрать и прогнать тесты (ThreadSanitizer)"
	@echo "  make test-all             - Прогнать все наборы тестов подряд"
	@echo "  make clean                - Удалить директорию build"

# --- Сборка библиотеки ---
build-debug:
	cmake --preset build_debug
	cmake --build --preset build_debug --target async_logger -j

build-release:
	cmake --preset build_release
	cmake --build --preset build_release --target async_logger -j

# --- Сборка и запуск sandbox ---
build-sandbox-debug:
	cmake --preset sandbox_debug
	cmake --build --preset sandbox_debug --target async_logger_main -j

build-sandbox-release:
	cmake --preset sandbox_release
	cmake --build --preset sandbox_release --target async_logger_main -j

run-sandbox-debug: build-sandbox-debug
	./build/sandbox_debug/sandbox/async_logger_main

run-sandbox-release: build-sandbox-release
	./build/sandbox_release/sandbox/async_logger_main

# --- Сборка и запуск тестов ---
build-test-debug:
	cmake --preset test_debug
	cmake --build --preset test_debug --target async_logger_tests -j

build-test-release:
	cmake --preset test_release
	cmake --build --preset test_release --target async_logger_tests -j

build-test-asan:
	cmake --preset test_asan_ubsan
	cmake --build --preset test_asan_ubsan --target async_logger_tests -j

build-test-tsan:
	cmake --preset test_tsan
	setarch x86_64 -R cmake --build --preset test_tsan --target async_logger_tests -j

run-test-debug: build-test-debug
	ctest --preset test_debug

run-test-release: build-test-release
	ctest --preset test_release

run-test-asan: build-test-asan
	ctest --preset test_asan_ubsan

run-test-tsan: build-test-tsan
	setarch x86_64 -R ctest --preset test_tsan

test-all: run-test-debug run-test-release run-test-asan run-test-tsan

# --- Очистка ---
clean:
	cmake -E rm -rf build