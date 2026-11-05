# BUP Smart Hall — common tasks (see README)
.PHONY: build test unit-test bench vendor image up down logs health clean

JOBS ?= $(shell nproc)

build:                 ## C++ server → backend/build/smarthall
	JOBS=$(JOBS) scripts/build.sh

unit-test: build       ## C++ unit tests (no camera / NPU needed)
	ctest --test-dir backend/build --output-on-failure

test: build            ## black-box tests against the real server (camera tests use the NPU when present)
	cd backend && ../.venv/bin/python -m pytest -q tests

bench: build           ## 12 cameras recognising at once on the face engine
	cd backend && ../.venv/bin/python tests/bench_cameras.py 30

vendor:                ## copy the host's DXRT into the Docker build context
	docker/prepare_vendor.sh

image: vendor          ## build the Docker image
	docker compose build

up:                    ## start / update the container
	docker compose up -d

down:
	docker compose down

logs:
	docker compose logs -f --tail=200

health:
	@curl -fsS http://127.0.0.1:$${PORT:-5000}/healthz && echo

clean:
	rm -rf backend/build
