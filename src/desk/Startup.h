#pragma once
namespace startup {
enum Mode { Cancel, Simulate, Inspect, Live };
Mode choose();
} // namespace startup
