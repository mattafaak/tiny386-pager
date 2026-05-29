# CI Workflows

## ci.yml — three jobs, all required

### build-host
Installs SDL 1.2 on ubuntu-22.04, runs `make host` to produce `tiny386-host`,
then smoke-tests it with `./tiny386-host --help`.

Run locally:
```
sudo apt-get install -y libsdl1.2-dev libsdl-dev
make host
./tiny386-host --help
```

### test-unit
Runs `make test-unit` (delegates to `tests/unit/Makefile`) and asserts the
output contains `0 failed`.

Run locally:
```
make test-unit
```

### lint
Installs cppcheck, then lints `core/` with `-DHOST_BUILD` and `esp/main/`
with `-DBUILD_ESP32 -DUSE_ES8311 -DUSE_LCD_ST7796`.  Only cppcheck *errors*
fail the build (`--error-exitcode=1`); warnings are reported but allowed.
Results are uploaded as the `cppcheck-results` artifact on every run.

Run locally:
```
sudo apt-get install -y cppcheck
cppcheck --error-exitcode=1 --suppress=missingInclude \
  --suppress=unusedFunction --suppress=unmatchedSuppression \
  -DHOST_BUILD core/
cppcheck --error-exitcode=1 --suppress=missingInclude \
  --suppress=unusedFunction --suppress=unmatchedSuppression \
  -DBUILD_ESP32 -DUSE_ES8311 -DUSE_LCD_ST7796 esp/main/
```

## Branch protection

To make all three jobs required on `main`, go to:
GitHub → Settings → Branches → Branch protection rules → main →
"Require status checks to pass before merging" → add `build-host`,
`test-unit`, and `lint`.
