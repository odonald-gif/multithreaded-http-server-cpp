SHELL := /usr/bin/env bash
BUILD_DIR ?= build/release
JOBS ?= $(shell nproc 2>/dev/null || echo 4)
PORT ?= 8080
BENCH_CONNECTIONS ?= 32
BENCH_REQUESTS ?= 4000

.PHONY: help configure build test check run docker docker-run docker-check bench clean

help:
	@printf '%s\n' \
	  'make configure     Configure Release build (Ninja, -Werror)' \
	  'make build         Build http_server' \
	  'make test          Build everything and run CTest' \
	  'make check         Run full 5-config matrix (scripts/check_all.sh)' \
	  'make run           Run server on 127.0.0.1:$(PORT)' \
	  'make docker        Build Docker image' \
	  'make docker-run    Run container on 127.0.0.1:$(PORT) (foreground)' \
	  'make docker-check  Build image + run scripts/docker_smoke.sh' \
	  'make bench         Benchmark a running server at 127.0.0.1:$(PORT)' \
	  'make clean         Remove build/'

configure:
	cmake -S . -B $(BUILD_DIR) -G Ninja -DCMAKE_BUILD_TYPE=Release -DHS_WERROR=ON

build: configure
	cmake --build $(BUILD_DIR) --target http_server -j$(JOBS)

test: configure
	cmake --build $(BUILD_DIR) -j$(JOBS)
	ctest --test-dir $(BUILD_DIR) --output-on-failure

check:
	bash scripts/check_all.sh

run: build
	./$(BUILD_DIR)/http_server --host 127.0.0.1 --port $(PORT)

docker:
	docker build -t multithreaded-http-server-cpp:local .

docker-run: docker
	docker run --rm -p $(PORT):8080 --name hs-demo multithreaded-http-server-cpp:local

docker-check:
	bash scripts/docker_smoke.sh

bench:
	python3 scripts/bench.py --url http://127.0.0.1:$(PORT)/health --connections $(BENCH_CONNECTIONS) --requests $(BENCH_REQUESTS)

clean:
	rm -rf build
