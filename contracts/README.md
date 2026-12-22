# Contracts

The interfaces this repo provides, one `.lidl` file each:

- `basecamp_api_settings.lidl` is `basecamp.api.settings.v1`, implemented by `app/SettingsService` and held to it by `tests/settings_contract_test.cpp`.
- `basecamp_api_home.lidl` is `basecamp.api.home.v1`, implemented by `app/HomeService` and held to it by `tests/home_contract_test.cpp`.
- `basecamp_api_frame.lidl` is `basecamp.api.frame.v1`, implemented by `app/FrameService` and held to it by `tests/frame_contract_test.cpp`.

How contracts are named, versioned and changed, and why they exist: `docs/roles-and-contracts.md` (sections 1–5c and 8).
