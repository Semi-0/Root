# Root - Functional Reactive Programming Library

**Root** is a lightweight, embedded-friendly Functional Reactive Programming (FRP) library for C++17+ designed for resource-constrained systems like ESP32.

## Features

- 🎯 **Simple API**: Pipe operators (`|`) for signals, method chaining (`.`) for behaviors
- 💾 **Zero Runtime Allocations**: Arena-based memory management
- 🔒 **Memory Safe**: Compile-time size checks and bounds validation
- ⚡ **Fault Tolerant**: Individual task failures don't crash the engine
- 🎨 **Functional Style**: Composable, pure transformations
- 📦 **Header-Only**: Single header file, no external dependencies

## Quick Start

```cpp
#include "root/root.h"

// Create engine
RootEngine<4096> engine;

// Create signals
auto raw_temp = [](int t) -> float { return 20.0f + (t % 10); };

// Build reactive pipeline: pipe for signals, methods for behaviors
auto cleaned = from(engine, raw_temp)
    | filter([](float c) { return c >= -10.0f && c <= 60.0f; })
    | fmap([](float c) { return c * 9.0f / 5.0f + 32.0f; });

auto smoothed = cleaned.hold(32.0f, ema(0.1f));

// Tick to process
for (int i = 0; i < 100; i++) {
    engine.tick(i);
}

float result = smoothed(100);
```

## API Overview

### Signal Operators (Pipe `|`)

- `arr(f)` - Apply pure function
- `filter(p)` - Filter with predicate
- `fmap(f)` - Map with Maybe-aware function

### Behavior Operators (Method `.`)

- `.hold(initial, reducer)` - Create standard behavior
- `.hold_throttled(initial, interval_ms)` - Create throttled behavior
- `.hold_window<N>(initial)` - Create window behavior
- `.perform(effect)` - Add side effects
- `.hold_model(model, updater, selector)` - Patcher pattern

## Design Philosophy

### Pipe for Signals, Methods for Behaviors

**Root** uses a simple design:

- **Pipe operators (`|`)**: For signal transformations (pure functions)
- **Method chaining (`.`)**: For behavior creation (stateful operations)

This avoids complex SFINAE while maintaining clear semantics:

```cpp
// Signals: Use pipe
auto transformed = from(engine, signal)
    | filter([](int x) { return x > 0; })
    | fmap([](int x) { return x * 2; });

// Behaviors: Use methods
auto accumulator = from(engine, signal).hold(0, sum);
auto throttled = from(engine, signal).hold_throttled(0, 100);

// Combined: Pipe signals, then method chain behaviors
auto result = (from(engine, raw_signal)
    | filter(...)
    | fmap(...))
    .hold(0, sum);
```

### Why This Design?

1. **Simple**: No complex SFINAE needed
2. **Clear**: Pipes = pure, Methods = stateful
3. **Composable**: Easy to mix signals and behaviors
4. **Compiles easily**: No template instantiation issues

## Memory Management

### Arena Allocation

Root uses **fixed-size memory pools** for zero runtime allocations:

```cpp
// Configure engine size
// Parameters: Pool Size, Max Tasks, Max Signal Bytes
RootEngine<4096, 64, 48> engine;
```

### Memory Limits

**Important**: Pipe chains have memory limits. Each pipe operation creates nested lambda captures:

- **Default limit**: 48 bytes per signal
- **Each pipe op**: Adds ~8-16 bytes
- **Recommended**: Keep chains to 2-3 operations

See [BEST_PRACTICES.md](BEST_PRACTICES.md) for details on:
- Pipe operator memory limits
- Counter patterns
- Memory budget planning

## Examples

### Temperature Monitoring

```cpp
RootEngine<4096> engine;

// Raw sensor reading
auto temp_c = [](int t) -> float { return 20.0f + (t % 10); };

// Pipeline: filter → convert → smooth → alert
auto clean_temp = from(engine, temp_c)
    | filter([](float c) { return c >= -10.0f && c <= 60.0f; });

auto temp_f = (clean_temp
    | fmap([](float c) { return c * 9.0f / 5.0f + 32.0f; }))
    .hold_throttled(32.0f, 100);

// Statistics
auto max_temp = from(engine, temp_f).hold(0.0f, max_fn);
auto min_temp = from(engine, temp_f).hold(1000.0f, min_fn);

// Side effects
int alert_count = 0;
(from(engine, temp_f)
    | filter([](float f) { return f > 90.0f || f < 50.0f; }))
    .perform([&alert_count](float f) { 
        alert_count++;
        std::cout << "Alert: " << f << "°F" << std::endl;
    });

// Usage
for (int i = 0; i < 100; i++) {
    engine.tick(i);
}

float max = max_temp(100);
float min = min_temp(100);
```

### Sensor Data Processing

```cpp
RootEngine<4096> engine;

auto sensor = [](int t) -> float { 
    return 25.0f + ((t % 100) - 50) * 0.1f; 
};

// Filter → Calibrate → Smooth → Accumulate
auto processed = (from(engine, sensor)
    | filter([](float x) { return x > 0 && x < 100; })
    | arr([](float x) { return x * 1.05f; }))  // Calibration
    .hold(0.0f, ema(0.2f))  // Smoothing
    .hold(0.0f, sum);        // Accumulation

for (int i = 0; i < 50; i++) {
    engine.tick(i);
}

float total = processed(50);
```

## Building

### Requirements

- C++17 or later
- No external dependencies (header-only)

### Compilation

```bash
# Compile tests
g++ -std=c++17 -I./include test/test_chain.cpp -o test_chain

# Run tests
./test_chain
```

## Documentation

- [README.md](README.md) - This file
- [BEST_PRACTICES.md](BEST_PRACTICES.md) - Best practices and counter patterns
- [API Reference](#api-reference) - Below

## API Reference

### Engine

```cpp
template<size_t MEMORY_POOL_SIZE = 4096, 
         size_t MAX_TASKS = 64, 
         size_t MAX_SIGNAL_BYTES = 48>
class RootEngine;

// Methods
void tick(int t);
void enable(int id);
void disable(int id);
EngineStats get_diagnostics() const;
void set_error_handler(std::function<void(const char*)> handler);
```

### Signals

```cpp
// Create signal from engine
template<typename Engine, typename Signal>
Chain<Engine, Signal> from(Engine& engine, Signal s);

// Signal operators (use pipe |)
arr(F f)         // Apply function
filter(P p)      // Filter with predicate
fmap(F f)        // Map with Maybe-aware function
```

### Behaviors

```cpp
// Behavior operators (use method chaining .)
.hold(State initial, Reducer r)              // Standard behavior
.hold_throttled(T initial, unsigned long ms) // Throttled behavior
.hold_window<N>(T initial)                   // Window behavior
.perform(EffectFn effect)                    // Side effects
.hold_model(Model m, Updater u, Selector s)  // Patcher pattern
```

### Reducers

```cpp
sum               // Sum reducer
product           // Product reducer
last_val          // Last value reducer
max_fn            // Maximum reducer
min_fn            // Minimum reducer
ema(float alpha)  // Exponential moving average
```

### Constants

```cpp
constant(T val)    // Constant signal
clock_signal       // Clock signal (returns time)
```

## License

Copyright (c) 2026

This library is provided as-is for educational and commercial use.

## Contributing

Contributions welcome! Please ensure:
- All tests pass
- Code follows existing style
- Memory limits are respected
- Documentation is updated

## See Also

- [BEST_PRACTICES.md](BEST_PRACTICES.md) - Detailed best practices guide
- Test files in `test/` directory for more examples
