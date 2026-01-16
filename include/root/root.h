#pragma once

// ============================================================================
// ADVANCED ESP32 FRP - V3.1 (Fixed SFINAE Pipes + Patcher + Legacy Support)
// ============================================================================

#include <cmath>
#include <cstdint>
#include <type_traits>
#include <new>
#include <algorithm>
#include <functional>
#include <stdexcept>
#include <string>

// --- PLATFORM ABSTRACTIONS ---
#ifndef ESP_PLATFORM
#ifndef MILLIS_DEFINED
#include <chrono>
inline unsigned long millis() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}
#define MILLIS_DEFINED
#endif
#include <iostream>
#define LOG_ERROR(msg) std::cerr << "[FRP ERROR] " << msg << std::endl
#else
#include "esp_timer.h"
#include "esp_log.h"
inline unsigned long millis() {
    return (unsigned long)(esp_timer_get_time() / 1000);
}
#define LOG_ERROR(msg) ESP_LOGE("FRP", "%s", msg)
#endif

// ============================================================================
// PART 1: TYPES & HELPERS
// ============================================================================

template<typename T>
struct Maybe {
    T value;
    bool has_value;
    constexpr Maybe() : value{}, has_value(false) {}
    constexpr Maybe(T v) : value(v), has_value(true) {}
};

template<typename T> constexpr Maybe<T> nothing() { return Maybe<T>(); }
template<typename T> constexpr Maybe<T> some(T v) { return Maybe<T>(v); }
template<typename T> struct is_maybe : std::false_type {};
template<typename T> struct is_maybe<Maybe<T>> : std::true_type {};

template<typename T>
struct ThrottledState {
    T value;
    unsigned long last_update;
};

// --- PATCHER HELPER (Command Pattern) ---
template<typename Model, typename ValueType>
struct Patch {
    ValueType Model::* target; 
    ValueType value;           
};

template<typename T, size_t N>
struct Window {
    T buffer[N];
    size_t head = 0;
    bool full = false;

    void push(T val) {
        buffer[head] = val;
        head = (head + 1) % N;
        if (head == 0) full = true;
    }

    const T& last(size_t index) const {
        if (index >= N) index = N - 1;
        size_t offset = (head - 1 - index + N) % N;
        if (!full && offset >= head) return buffer[0]; 
        return buffer[offset];
    }
    
    const T& current() const { return last(0); }
    bool has(size_t index) const { return full || (index < head); }
    size_t size() const { return full ? N : head; }
};

// --- CAUSAL WINDOW (Time-Aware with Demand Tracking) ---
template<typename T, size_t MAX_N>
struct CausalWindow {
    struct Entry { 
        T value; 
        uint32_t dt; 
    };
    Entry buffer[MAX_N];
    size_t head = 0;
    size_t count = 0;
    size_t demand_limit = 1; // Start with 1-sample memory (Demand Aware)

    void push(T val, uint32_t dt) {
        buffer[head % MAX_N] = {val, dt};
        head++;
        if (count < MAX_N) count++;
    }

    // Yampa-style Lookup: "Give me the value from X milliseconds ago"
    T lookup_ms(uint32_t ms_ago) const {
        if (count == 0) return T{}; // Empty window
        
        uint32_t total_dt = 0;
        // Start from most recent and work backwards
        for (size_t i = 0; i < count; i++) {
            size_t idx = (head - 1 - i + MAX_N) % MAX_N;
            
            // If we've accumulated enough time, this entry was active
            if (total_dt >= ms_ago) {
                return buffer[idx].value;
            }
            
            // Add this entry's dt to the total (before checking next)
            total_dt += buffer[idx].dt;
        }
        
        // If we haven't found it, return the oldest entry
        size_t oldest_idx = (head - count + MAX_N) % MAX_N;
        return buffer[oldest_idx].value;
    }

    // Standard Index Lookup (with demand tracking)
    const T& last(size_t index) {
        if (index >= demand_limit) demand_limit = std::min(MAX_N, index + 1);
        if (index >= count) index = count - 1;
        size_t idx = (head - 1 - index + MAX_N) % MAX_N;
        return buffer[idx].value;
    }
    
    // Const version for read-only access
    const T& last(size_t index) const {
        if (index >= count) {
            if (count == 0) return buffer[0].value; // Fallback
            index = count - 1;
        }
        size_t idx = (head - 1 - index + MAX_N) % MAX_N;
        return buffer[idx].value;
    }

    const T& current() const { 
        if (count == 0) return buffer[0].value; // Fallback
        return buffer[(head - 1 + MAX_N) % MAX_N].value; 
    }

    size_t size() const { return count; }
    bool has(size_t index) const { return index < count; }
};

template<typename T>
using SignalHandle = std::function<T(int)>;

// ============================================================================
// PART 2: BEHAVIOR
// ============================================================================

template<typename State, typename UpdateFn>
class Behavior {
    State state_;
    UpdateFn update_;
    int last_t_ = -1;
public:
    constexpr Behavior(State initial, UpdateFn fn) : state_(initial), update_(fn) {}

    template<typename Signal>
    inline void tick(const Signal& signal, int t) {
        if (t > last_t_) {
            for (int i = last_t_ + 1; i <= t; i++) {
                auto val = signal(i);
                using V = decltype(val);
                if constexpr (is_maybe<V>::value) {
                    if (val.has_value) state_ = update_(state_, val.value);
                } else {
                    state_ = update_(state_, val);
                }
            }
            last_t_ = t;
        }
    }
    
    State get() const { return state_; }
    
    // Backward compatibility for tests
    template<typename Signal>
    State sample(Signal signal, int t) {
        tick(signal, t);
        return state_;
    }
    
    void reset(State new_state) { state_ = new_state; last_t_ = -1; }
    void reset() { last_t_ = -1; }
    void set_state(State s) { state_ = s; }
};

// ============================================================================
// PART 3: THE ENGINE
// ============================================================================

struct EngineStats {
    size_t pool_used;
    size_t pool_total;
    int tasks_active;
    int tasks_total;
    int last_tick_failures;
};

template<size_t MEMORY_POOL_SIZE = 4096, size_t MAX_TASKS = 64, size_t MAX_SIGNAL_BYTES = 48>
class EspFRP {
private:
    alignas(void*) uint8_t memory_pool_[MEMORY_POOL_SIZE];
    size_t pool_offset_ = 0;

    struct Task {
        void* behavior_ptr;
        alignas(void*) uint8_t signal_storage[MAX_SIGNAL_BYTES];
        void (*tick_fn)(void*, void*, int);
        bool active = true;
    };
    Task tasks_[MAX_TASKS];
    int task_count_ = 0;
    int last_tick_failures_ = 0;
    std::function<void(const char*)> error_handler_;

public:
    EspFRP() : pool_offset_(0), task_count_(0) {
        error_handler_ = [](const char* msg) { LOG_ERROR(msg); };
    }

    void set_error_handler(std::function<void(const char*)> handler) {
        error_handler_ = handler;
    }

    template<typename T>
    T* manage(const T& data) {
        size_t aligned_size = (sizeof(T) + alignof(void*) - 1) & ~(alignof(void*) - 1);
        if (pool_offset_ + aligned_size > MEMORY_POOL_SIZE) {
            error_handler_("FRP Fatal: Pool exhausted in manage()");
            throw std::bad_alloc();
        }
        void* ptr = &memory_pool_[pool_offset_];
        T* obj = new (ptr) T(data);
        pool_offset_ += aligned_size;
        return obj;
    }

    template<typename T, typename... Args>
    T* allocate_behavior(Args&&... args) {
        size_t aligned_size = (sizeof(T) + alignof(void*) - 1) & ~(alignof(void*) - 1);
        if (pool_offset_ + aligned_size > MEMORY_POOL_SIZE) {
            std::string msg = "FRP Fatal: Pool Full (" + std::to_string(pool_offset_) + ")";
            error_handler_(msg.c_str());
            throw std::bad_alloc(); 
        }
        void* ptr = &memory_pool_[pool_offset_];
        T* obj = new (ptr) T(std::forward<Args>(args)...);
        pool_offset_ += aligned_size;
        return obj;
    }

    template<typename Beh, typename Sig>
    void register_task(Beh* b, const Sig& s) {
        static_assert(sizeof(Sig) <= MAX_SIGNAL_BYTES, "Signal capture too large");
        if (task_count_ >= static_cast<int>(MAX_TASKS)) {
            error_handler_("FRP Fatal: Task Limit Exceeded");
            throw std::length_error("FRP Task Limit");
        }
        Task& t = tasks_[task_count_];
        t.behavior_ptr = b;
        new (t.signal_storage) Sig(s);
        t.tick_fn = [](void* b_ptr, void* s_ptr, int time) {
            static_cast<Beh*>(b_ptr)->tick(*reinterpret_cast<Sig*>(s_ptr), time);
        };
        t.active = true;
        task_count_++;
    }

    void tick(int t) {
        last_tick_failures_ = 0;
        for (int i = 0; i < task_count_; i++) {
            if (tasks_[i].active) {
                try {
                    tasks_[i].tick_fn(tasks_[i].behavior_ptr, tasks_[i].signal_storage, t);
                } catch (const std::exception& e) {
                    last_tick_failures_++;
                    std::string msg = "Task " + std::to_string(i) + " failed: " + e.what();
                    error_handler_(msg.c_str());
                } catch (...) {
                    last_tick_failures_++;
                    error_handler_("Unknown task failure");
                }
            }
        }
    }
    
    void enable(int id) { if (id >= 0 && id < task_count_) tasks_[id].active = true; }
    void disable(int id) { if (id >= 0 && id < task_count_) tasks_[id].active = false; }
    
    EngineStats get_diagnostics() const {
        return EngineStats{pool_offset_, MEMORY_POOL_SIZE, task_count_, static_cast<int>(MAX_TASKS), last_tick_failures_};
    }
    
    // Legacy accessors
    size_t get_pool_used() const { return pool_offset_; }
    int get_task_count() const { return task_count_; }
    size_t get_pool_size() const { return MEMORY_POOL_SIZE; }
};

// ============================================================================
// PART 4: FLUENT BUILDER (Simplified: Pipe for signals, methods for behaviors)
// ============================================================================

template<typename Engine, typename Signal>
struct Chain {
    Engine& engine;
    Signal signal;

    // --- PIPE OPERATOR: Only for signal operators (arr, filter, fmap) ---
    template<typename Op>
    auto operator | (const Op& op) const {
        // Pipe operator only works with signal operators
        // They take a signal and return a signal
        auto new_sig = op(signal);
        return Chain<Engine, decltype(new_sig)>{engine, new_sig};
    }

    // --- STANDARD METHODS ---
    template<typename State, typename Reducer>
    auto hold(State initial, Reducer r) const {
        using BehType = Behavior<State, Reducer>;
        BehType* b = engine.template allocate_behavior<BehType>(initial, r);
        engine.register_task(b, signal);
        return [b](int) { return b->get(); };
    }

    // --- PATCHER / HOLD_MODEL ---
    template<typename Model, typename Updater, typename Selector>
    auto hold_model(Model initial_model, Updater updater, Selector selector) const {
        using Input = decltype(signal(0));
        using Output = decltype(selector(initial_model));

        struct InPlaceBehavior {
            Model state;
            Updater update_fn;
            Selector select_fn;
            int last_t = -1;

            Output tick_and_select(const Input& val, int t) {
                if (t > last_t) {
                    update_fn(state, val); 
                    last_t = t;
                }
                return select_fn(state);
            }
            Output get_current() const { return select_fn(state); }
            void tick(const Input& val, int t) { tick_and_select(val, t); }
        };

        auto* b = engine.template allocate_behavior<InPlaceBehavior>(initial_model, updater, selector);
        engine.register_task(b, signal);

        return [b](int t) -> Output { return b->get_current(); };
    }

    template<typename T>
    auto hold_throttled(T initial_val, unsigned long interval_ms) const {
        using StateType = ThrottledState<T>;
        auto sampler = [interval_ms](StateType state, T input) {
            unsigned long now = millis();
            if (now - state.last_update >= interval_ms) return StateType{input, now};
            return state;
        };
        using BehType = Behavior<StateType, decltype(sampler)>;
        StateType init_state = {initial_val, 0};
        BehType* b = engine.template allocate_behavior<BehType>(init_state, sampler);
        engine.register_task(b, signal);
        return [b](int) { return b->get().value; };
    }
    
    // --- HOLD WINDOW ---
    template<size_t N, typename T>
    auto hold_window(T initial_val) const {
        using WindowType = Window<T, N>;
        auto update_fn = [](WindowType w, T val) {
            w.push(val);
            return w;
        };
        WindowType init_window;
        for (size_t i = 0; i < N; i++) init_window.push(initial_val);

        using BehType = Behavior<WindowType, decltype(update_fn)>;
        BehType* b = engine.template allocate_behavior<BehType>(init_window, update_fn);
        engine.register_task(b, signal);
        return [b](int) { return b->get(); };
    }

    // --- HOLD LAZY WINDOW (Time-Aware Causal Window) ---
    template<size_t MAX_N, typename T>
    auto hold_lazy_window(T initial_val) const {
        using WindowType = CausalWindow<T, MAX_N>;
        
        // Store window directly in arena, behavior stores pointer
        WindowType* window_ptr = engine.template allocate_behavior<WindowType>();
        window_ptr->push(initial_val, 0);
        
        // Track last millis separately (can be stored in a small struct if needed)
        struct TimeState {
            uint32_t last_millis;
            TimeState() : last_millis(millis()) {}
        };
        TimeState* time_state = engine.template allocate_behavior<TimeState>();
        
        // Create signal that captures both pointers
        auto time_aware_signal = [window_ptr, time_state, signal = this->signal](int t) {
            uint32_t now = millis();
            uint32_t dt = now - time_state->last_millis;
            T val = signal(t);
            window_ptr->push(val, dt);
            time_state->last_millis = now;
            return val; // Return value for behavior (though we don't use it)
        };
        
        // Create a dummy behavior just to register the task
        struct VoidState {};
        auto dummy_update = [](VoidState s, T) { return s; };
        using BehType = Behavior<VoidState, decltype(dummy_update)>;
        BehType* b = engine.template allocate_behavior<BehType>(VoidState{}, dummy_update);
        engine.register_task(b, time_aware_signal);
        
        // Return a handle that gives direct access to the window
        return [window_ptr](int) -> WindowType& {
            return *window_ptr;
        };
    }

    // --- HOLD LAZY WINDOW SIGNAL (Composable Version) ---
    // Returns a signal instead of window reference, allowing further composition
    template<size_t MAX_N, typename T>
    auto hold_lazy_window_signal(T initial_val) const {
        using WindowType = CausalWindow<T, MAX_N>;
        
        // Store window directly in arena
        WindowType* window_ptr = engine.template allocate_behavior<WindowType>();
        window_ptr->push(initial_val, 0);
        
        // Track time state
        struct TimeState {
            uint32_t last_millis;
            TimeState() : last_millis(millis()) {}
        };
        TimeState* time_state = engine.template allocate_behavior<TimeState>();
        
        // Create signal that populates the window
        auto time_aware_signal = [window_ptr, time_state, signal = this->signal](int t) {
            uint32_t now = millis();
            uint32_t dt = now - time_state->last_millis;
            T val = signal(t);
            window_ptr->push(val, dt);
            time_state->last_millis = now;
            return val;
        };
        
        // Register task
        struct VoidState {};
        auto dummy_update = [](VoidState s, T) { return s; };
        using BehType = Behavior<VoidState, decltype(dummy_update)>;
        BehType* b = engine.template allocate_behavior<BehType>(VoidState{}, dummy_update);
        engine.register_task(b, time_aware_signal);
        
        // Return a signal that returns the current window value (composable!)
        return [window_ptr](int) -> T {
            return window_ptr->current();
        };
    }

    template<typename EfFn>
    auto perform(EfFn effect) const {
        struct VoidState {};
        auto runner = [effect](VoidState s, auto val) {
            using V = decltype(val);
            if constexpr (is_maybe<V>::value) {
                if (val.has_value) effect(val.value);
            } else {
                effect(val);
            }
            return s;
        };
        hold(VoidState{}, runner);
        return *this;
    }

    // --- DELAY OPERATOR (Time-Aware Delay) ---
    template<size_t MAX_N = 100>
    auto delay(uint32_t delay_ms) const {
        using T = decltype(signal(0));
        using WindowType = CausalWindow<T, MAX_N>;
        
        // Allocate window in arena
        WindowType* arena_cell = engine.template allocate_behavior<WindowType>();
        
        // Track time state
        struct TimeState { 
            uint32_t last_m; 
            TimeState() : last_m(millis()) {}
        };
        TimeState* t_state = engine.template allocate_behavior<TimeState>();
        
        // Background observer task that populates the window
        auto spy_task = [arena_cell, t_state, signal = this->signal](int t) {
            uint32_t now = millis();
            uint32_t dt = now - t_state->last_m;
            T val = signal(t);
            arena_cell->push(val, dt);
            t_state->last_m = now;
            return val;
        };
        
        // Register the memory-builder task
        struct VoidState {};
        auto dummy_update = [](VoidState s, T) { return s; };
        using BehType = Behavior<VoidState, decltype(dummy_update)>;
        BehType* b = engine.template allocate_behavior<BehType>(VoidState{}, dummy_update);
        engine.register_task(b, spy_task);
        
        // Return a pure signal that looks back in time
        return [arena_cell, delay_ms](int t) -> T {
            // Look back delay_ms milliseconds in the causal window
            return arena_cell->lookup_ms(delay_ms);
        };
    }
};

template<typename Engine, typename Signal>
auto from(Engine& engine, Signal s) {
    return Chain<Engine, Signal>{engine, s};
}

// ============================================================================
// PART 5: OPERATORS
// ============================================================================

template<typename F>
constexpr auto arr(F f) {
    return [f](auto sig) { return [f, sig](int t) { return f(sig(t)); }; };
}

template<typename F>
constexpr auto fmap(F f) {
    return [f](auto sig) {
        return [f, sig](int t) {
            auto v = sig(t);
            if constexpr (is_maybe<decltype(v)>::value) {
                using R = decltype(f(v.value));
                return v.has_value ? some(f(v.value)) : nothing<R>();
            } else {
                return some(f(v));
            }
        };
    };
}

template<typename P>
constexpr auto filter(P p) {
    return [p](auto sig) {
        return [p, sig](int t) {
            auto v = sig(t);
            using V = decltype(v);
            if constexpr (is_maybe<V>::value) {
                return (v.has_value && p(v.value)) ? v : nothing<decltype(v.value)>();
            } else {
                return p(v) ? some(v) : nothing<V>();
            }
        };
    };
}

// Pipe-compatible Chain Operators
template<typename State, typename Reducer>
struct HoldOperator {
    State initial;
    Reducer r;
    template<typename ChainType>
    auto operator()(const ChainType& chain) const {
        return chain.hold(initial, r);
    }
};

template<typename State, typename Reducer>
auto hold(State initial, Reducer r) {
    return HoldOperator<State, Reducer>{initial, r};
}

template<typename Model, typename Updater, typename Selector>
struct HoldModelOperator {
    Model m;
    Updater u;
    Selector s;
    template<typename ChainType>
    auto operator()(const ChainType& chain) const {
        return chain.hold_model(m, u, s);
    }
};

template<typename Model, typename Updater, typename Selector>
auto hold_model(Model m, Updater u, Selector s) {
    return HoldModelOperator<Model, Updater, Selector>{m, u, s};
}

template<typename T>
struct HoldThrottledOperator {
    T initial_val;
    unsigned long interval_ms;
    template<typename ChainType>
    auto operator()(const ChainType& chain) const {
        return chain.hold_throttled(initial_val, interval_ms);
    }
};

template<typename T>
auto hold_throttled(T initial_val, unsigned long interval_ms) {
    return HoldThrottledOperator<T>{initial_val, interval_ms};
}

template<size_t N, typename T>
struct HoldWindowOperator {
    T initial_val;
    template<typename ChainType>
    auto operator()(const ChainType& chain) const {
        return chain.template hold_window<N>(initial_val);
    }
};

template<size_t N, typename T>
auto hold_window(T initial_val) {
    return HoldWindowOperator<N, T>{initial_val};
}

template<size_t MAX_N, typename T>
struct HoldLazyWindowOperator {
    T initial_val;
    template<typename ChainType>
    auto operator()(const ChainType& chain) const {
        return chain.template hold_lazy_window<MAX_N>(initial_val);
    }
};

template<size_t MAX_N, typename T>
auto hold_lazy_window(T initial_val) {
    return HoldLazyWindowOperator<MAX_N, T>{initial_val};
}

template<typename EfFn>
struct PerformOperator {
    EfFn effect;
    template<typename ChainType>
    auto operator()(const ChainType& chain) const {
        return chain.perform(effect);
    }
};

template<typename EfFn>
auto perform(EfFn effect) {
    return PerformOperator<EfFn>{effect};
}

// --- DELAY OPERATOR (Pipe-Compatible) ---
template<size_t MAX_N = 100>
struct DelayOperator {
    uint32_t delay_ms;
    
    // For Chain objects (method chaining)
    template<typename Engine, typename Signal>
    auto operator()(const Chain<Engine, Signal>& chain) const {
        return chain.template delay<MAX_N>(delay_ms);
    }
    
    // For signals (pipe operator) - create a new Chain first
    template<typename Signal>
    auto operator()(const Signal& sig) const {
        // This won't work directly - delay needs an engine
        // So we need to wrap it differently
        static_assert(sizeof(Signal) == 0, "delay() must be used as a method on Chain, not as a pipe operator");
        return sig;
    }
};

template<size_t MAX_N = 100>
auto delay(uint32_t ms) {
    return DelayOperator<MAX_N>{ms};
}

// ============================================================================
// PART 6: REDUCERS & CONSTANTS
// ============================================================================

constexpr auto sum = [](auto s, auto v) { return s + v; };
constexpr auto product = [](auto s, auto v) { return s * v; };
constexpr auto last_val = [](auto s, auto v) { return v; };
constexpr auto max_fn = [](auto s, auto v) { using std::max; return max(s, v); };
constexpr auto min_fn = [](auto s, auto v) { using std::min; return min(s, v); };

inline auto ema(float alpha) {
    return [alpha](float s, float v) { return alpha * v + (1.0f - alpha) * s; };
}

// Pre-defined EMA functions
const auto ema_01 = ema(0.1f);
const auto ema_02 = ema(0.2f);
const auto ema_03 = ema(0.3f);
const auto ema_05 = ema(0.5f);

constexpr auto constant = [](auto val) { return [val](int) { return val; }; };
constexpr auto clock_signal = [](int t) { return t; };
constexpr auto clock_sig = clock_signal;

// Compose operator for backward compatibility
template<typename SF1, typename SF2>
constexpr auto compose(SF1 sf1, SF2 sf2) {
    return [sf1, sf2](auto signal) {
        return sf2(sf1(signal));
    };
}

template<typename F>
constexpr auto make_signal(F f) {
    return f;
}

template<typename State, typename UpdateFn>
constexpr auto make_behavior(State initial, UpdateFn fn) {
    return Behavior<State, UpdateFn>(initial, fn);
}

template<typename State, typename UpdateFn>
using StreamingBehavior = Behavior<State, UpdateFn>;

template<typename Signal>
auto delta(Signal sig) {
    auto prev = sig(0);
    return [sig, prev](int t) mutable {
        auto current = sig(t);
        auto diff = current - prev;
        prev = current;
        return diff;
    };
}

// Example accumulator (backward compatibility)
inline auto example_simple_accumulator() {
    auto clock_plus_1 = arr([](int x) { return x + 1; });
    auto network = clock_plus_1(clock_signal);
    auto accumulator = make_behavior(0, sum);
    
    return [network, accumulator](int t) mutable {
        accumulator.tick(network, t);
        return accumulator.get();
    };
}

// ============================================================================
// PART 7: LEGACY APPLICATION CLASSES (Restored for Tests)
// ============================================================================

class SmartSensor {
private:
    float raw_input_ = 0.0f;
    float last_valid_ = 0.0f;
    SignalHandle<float> output_;

public:
    template<typename Engine>
    SmartSensor(Engine& frp) {
        auto chain = from(frp, [this](int){ return this->raw_input_; });
        output_ = chain.hold(0.0f, ema(0.3f));
    }
    float update(float raw) {
        float dist = std::abs(raw - last_valid_);
        float thresh = (last_valid_ != 0) ? std::abs(last_valid_) * 0.5f : 1000.0f;
        if (last_valid_ != 0 && dist > thresh) return last_valid_;
        raw_input_ = raw;
        return output_(0);
    }
    float get() const { return output_(0); }
};

class SensorFusion {
private:
    float* sensors_ = nullptr;
    int count_ = 0;
    SignalHandle<float> output_;

public:
    template<typename Engine>
    SensorFusion(Engine& frp) {
        auto sum_sig = [this](int) {
            float t = 0; 
            if (this->sensors_) for (int i = 0; i < this->count_; i++) t += this->sensors_[i];
            return t;
        };
        auto cnt_sig = [this](int) { return (float)this->count_; };
        
        auto sum_beh = from(frp, sum_sig).hold(0.0f, sum);
        auto cnt_beh = from(frp, cnt_sig).hold(0.0f, sum);

        output_ = [sum_beh, cnt_beh](int t) {
            float s = sum_beh(t);
            float c = cnt_beh(t);
            return (c > 0) ? s / c : 0.0f;
        };
    }
    float calculate(float* data, int n, int t) {
        sensors_ = data;
        count_ = n;
        return output_(t);
    }
    
    // Legacy alias for tests
    float get_average_temperature(float* data, int n, int t) {
        return calculate(data, n, t);
    }
};

class RateLimiter {
private:
    bool trigger_ = false;
    SignalHandle<bool> output_;

public:
    template<typename Engine>
    RateLimiter(Engine& frp, unsigned long ms) {
        auto chain = from(frp, [this](int){ return this->trigger_; });
        output_ = chain.hold_throttled(false, ms);
    }
    bool should_trigger() { return output_(0); }
    void trigger() { trigger_ = true; }
    void release() { trigger_ = false; }
};

class SmartThermostat {
private:
    float current_ = 0.0f;
    float target_ = 20.0f;
    SignalHandle<float> smoothed_;
    SignalHandle<float> control_;

public:
    template<typename Engine>
    SmartThermostat(Engine& frp, int pin, float Kp=10.0f, float Ki=0.1f) {
        auto raw = [this](int) { return this->current_; };
        auto tgt = [this](int) { return this->target_; };
        
        auto smooth_chain = from(frp, raw);
        smoothed_ = smooth_chain.hold(20.0f, ema(0.1f));
        
        auto err_sig = [tgt, this](int t) { return tgt(t) - this->smoothed_(t); };
        
        auto int_chain = from(frp, err_sig);
        auto int_sig = int_chain.hold(0.0f, sum);
        
        control_ = [err_sig, int_sig, Kp, Ki](int t) {
            float out = (Kp * err_sig(t)) + (Ki * int_sig(t));
            return std::max(0.0f, std::min(255.0f, out));
        };
        
        from(frp, control_).perform([pin](float v) { (void)v; });
    }

    float update(float val, int t) {
        current_ = val;
        return smoothed_(t);
    }
    void set_target(float t) { target_ = t; }
    float get_temperature() const { return smoothed_(0); }
    float get_error_integral() const { return 0.0f; }
    void reset() { current_ = 0.0f; target_ = 20.0f; }
};
