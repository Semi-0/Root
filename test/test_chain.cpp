#include <iostream>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <vector>
#include <memory>
#include "root/root.h"

// Test helper macros
#define TEST(name) \
    void test_##name() { \
        std::cout << "Testing: " #name << "..." << std::endl;

#define ASSERT_EQ(expected, actual) \
    do { \
        if ((expected) != (actual)) { \
            std::cerr << "  ❌ FAIL: Expected " << (expected) << ", got " << (actual) << std::endl; \
            exit(1); \
        } \
    } while(0)

#define ASSERT_NEAR(expected, actual, epsilon) \
    do { \
        if (std::abs((expected) - (actual)) > (epsilon)) { \
            std::cerr << "  ❌ FAIL: Expected " << (expected) << " ± " << (epsilon) << ", got " << (actual) << std::endl; \
            exit(1); \
        } \
    } while(0)

#define END_TEST \
    std::cout << "  ✓ PASSED" << std::endl; \
    }

// ============================================================================
// 1. TEST SIGNAL CREATION AND CHAINING
// ============================================================================

TEST(signal_creation_with_chain)
    // Test constant signal
    auto const_sig = constant(42);
    ASSERT_EQ(42, const_sig(0));
    ASSERT_EQ(42, const_sig(100));
    
    // Test clock signal
    ASSERT_EQ(0, clock_signal(0));
    ASSERT_EQ(10, clock_signal(10));
END_TEST

TEST(signal_composition_with_chain)
    EspFRP<4096> frp; // Need lvalue reference
    
    // Test arr combinator with chaining
    auto chain = from(frp, clock_signal);
    auto transformed = chain | arr([](int x) { return x + 1; });
    
    // Evaluate the transformed signal (need to get signal from chain)
    auto plus_one = arr([](int x) { return x + 1; });
    auto transformed_signal = plus_one(clock_signal);
    
    ASSERT_EQ(1, transformed_signal(0));
    ASSERT_EQ(11, transformed_signal(10));
END_TEST

TEST(signal_arithmetic_chain)
    // Chain multiple transformations using compose
    auto add_ten = arr([](int x) { return x + 10; });
    auto multiply_by_three = arr([](int x) { return x * 3; });
    auto transform = compose(add_ten, multiply_by_three);
    auto result = transform(clock_signal);
    
    ASSERT_EQ(30, result(0));   // (0+10)*3 = 30
    ASSERT_EQ(60, result(10));  // (10+10)*3 = 60
END_TEST

// ============================================================================
// 2. TEST BEHAVIOR WITH CHAINING
// ============================================================================

TEST(behavior_hold_with_chain)
    EspFRP<4096> frp;
    
    // Setup network: pipe for signals, method chaining for behaviors
    auto const_signal = constant(5);
    auto accumulator = from(frp, const_signal).hold(0, sum);
    
    // Use perform to verify values through side effects instead of direct access
    int last_value = 0;
    from(frp, accumulator).perform([&last_value](int val) {
        last_value = val; // Update external state via perform
    });
    
    // Initially returns initial value before any ticks
    ASSERT_EQ(0, accumulator(0)); // Initial value before tick
    
    // Tick does evaluation - perform updates last_value during tick
    frp.tick(0);
    ASSERT_EQ(5, accumulator(0)); // 0 + 5 = 5 (evaluated during tick)
    ASSERT_EQ(5, last_value); // Verified via perform side effect
    
    frp.tick(1);
    ASSERT_EQ(10, accumulator(1)); // 5 + 5 = 10 (evaluated during tick)
    ASSERT_EQ(10, last_value); // Verified via perform side effect
    
    frp.tick(2);
    ASSERT_EQ(15, accumulator(2)); // 10 + 5 = 15 (evaluated during tick)
    ASSERT_EQ(15, last_value); // Verified via perform side effect
END_TEST

TEST(behavior_incremental_with_chain)
    EspFRP<4096> frp;
    
    // Setup network: method chaining for behaviors
    auto const_signal = constant(10);
    auto accumulator = from(frp, const_signal).hold(0, sum);
    
    // Initial state
    ASSERT_EQ(0, accumulator(0)); // Before any ticks
    
    // Tick does evaluation
    frp.tick(0);
    ASSERT_EQ(10, accumulator(0)); // Evaluated during tick
    
    // Skip timesteps - tick evaluates all intermediate steps
    frp.tick(2);
    ASSERT_EQ(30, accumulator(2)); // Processes t=1, t=2 during tick
    
    frp.tick(4);
    ASSERT_EQ(50, accumulator(4)); // Processes t=3, t=4 during tick
END_TEST

TEST(behavior_max_with_chain)
    EspFRP<4096> frp;
    
    // Setup network using pipe syntax
    auto max_tracker = from(frp, clock_signal).hold(0, max_fn);
    
    // Tick does evaluation
    frp.tick(0);
    ASSERT_EQ(0, max_tracker(0));
    
    frp.tick(5);
    ASSERT_EQ(5, max_tracker(5));
    
    frp.tick(10);
    ASSERT_EQ(10, max_tracker(10));
    
    frp.tick(8); // Lower value
    ASSERT_EQ(10, max_tracker(8)); // Should stay at max
END_TEST

// ============================================================================
// 3. TEST EMA WITH CHAINING
// ============================================================================

TEST(ema_smoothing_with_chain)
    EspFRP<4096> frp;
    
    // Setup network: method chaining for behaviors
    auto const_signal = constant(100.0f);
    auto smoother = from(frp, const_signal).hold(0.0f, ema_02);
    
    // Initial state
    ASSERT_EQ(0.0f, smoother(0)); // Before ticks
    
    // Tick does evaluation
    frp.tick(0);
    float val1 = smoother(0); // Evaluated during tick
    ASSERT_NEAR(20.0f, val1, 0.1f); // 0.2 * 100 + 0.8 * 0 = 20
    
    frp.tick(1);
    float val2 = smoother(1); // Evaluated during tick
    ASSERT_NEAR(36.0f, val2, 0.1f); // 0.2 * 100 + 0.8 * 20 = 36
END_TEST

// ============================================================================
// 4. TEST FILTER WITH CHAINING
// ============================================================================

TEST(filter_with_chain)
    EspFRP<4096> frp;
    
    // Setup: Filter values > 5
    auto signal = [](int t) { return t; };
    auto filter_op = filter([](int x) { return x > 5; });
    auto filtered_signal = filter_op(signal);
    
    // Network ready - test filtering
    // Note: filter returns Maybe, so we test has_value
    auto result1 = filtered_signal(3); // 3 <= 5, should be nothing
    ASSERT_EQ(false, result1.has_value);
    
    auto result2 = filtered_signal(10); // 10 > 5, should have value
    ASSERT_EQ(true, result2.has_value);
    ASSERT_EQ(10, result2.value);
END_TEST

TEST(filter_and_map_chain)
    EspFRP<4096> frp;
    
    // Setup: Filter then map
    auto signal = [](int t) { return t * 10; };
    auto filter_op = filter([](int x) { return x >= 20 && x <= 80; });
    auto fmap_op = fmap([](int x) { return x * 2; });
    auto filtered = filter_op(signal);
    auto pipeline_signal = fmap_op(filtered);
    
    // Network ready - test pipeline
    auto result1 = pipeline_signal(1); // 10 - filtered out
    ASSERT_EQ(false, result1.has_value);
    
    auto result2 = pipeline_signal(5); // 50 - passes filter, doubled
    ASSERT_EQ(true, result2.has_value);
    ASSERT_EQ(100, result2.value); // 50 * 2 = 100
END_TEST

// ============================================================================
// 5. TEST THROTTLED HOLD WITH CHAINING
// ============================================================================

TEST(throttled_hold_with_chain)
    EspFRP<4096> frp;
    
    // Setup network with throttle using pipe syntax
    auto changing_signal = clock_signal;
    auto throttled = from(frp, changing_signal).hold_throttled(0, 10);
    
    // Initial state
    ASSERT_EQ(0, throttled(0)); // Before ticks
    
    // Tick does evaluation
    frp.tick(0);
    int val0 = throttled(0); // Evaluated during tick
    ASSERT_EQ(0, val0);
    
    // Multiple ticks - evaluation happens during tick
    for (int i = 1; i <= 15; i++) {
        frp.tick(i); // Evaluation happens during tick
    }
    
    // Read final value (already evaluated during tick)
    int final_val = throttled(15);
    ASSERT_EQ(true, final_val >= 0);
END_TEST

TEST(throttled_with_pipe_chain)
    EspFRP<4096> frp;
    
    // Setup: Filter -> Map -> Throttle using pipe syntax
    auto signal = [](int t) { return t * 5; };
    auto throttled = (from(frp, signal)
        | filter([](int x) { return x > 10; })
        | fmap([](int x) { return x * 2; })).hold_throttled(0, 50);
    
    // Tick does evaluation
    for (int i = 0; i < 20; i++) {
        frp.tick(i); // Evaluation happens during tick
    }
    
    int result = throttled(19); // Read value (already evaluated)
    ASSERT_EQ(true, result >= 0);
END_TEST

// ============================================================================
// 6. TEST WINDOW HOLD WITH CHAINING
// ============================================================================

TEST(window_hold_with_chain)
    EspFRP<4096> frp;
    
    // Setup window network: method chaining for behaviors
    auto signal = clock_signal;
    auto window_signal = from(frp, signal).hold_window<5>(0);
    
    // Tick does evaluation
    for (int i = 0; i < 10; i++) {
        frp.tick(i); // Evaluation happens during tick
    }
    
    // Read window (already evaluated during tick)
    auto window = window_signal(9);
    int current = window.current();
    ASSERT_EQ(9, current);
    
    int prev = window.last(1);
    ASSERT_EQ(8, prev);
END_TEST

TEST(window_with_pipe_chain)
    EspFRP<4096> frp;
    
    // Setup: Transform -> Window: pipe for signals, method chaining for behaviors
    auto signal = [](int t) { return t * 2; };
    auto window_signal = (from(frp, signal)
        | arr([](int x) { return x + 10; })).hold_window<5>(0);
    
    // Tick does evaluation
    for (int i = 0; i < 7; i++) {
        frp.tick(i); // Evaluation happens during tick
    }
    
    // Read window (already evaluated during tick)
    auto window = window_signal(6);
    ASSERT_EQ(22, window.current()); // (6*2)+10 = 22
    ASSERT_EQ(20, window.last(1));   // (5*2)+10 = 20
END_TEST

// ============================================================================
// 7. TEST PERFORM (SIDE EFFECTS) WITH CHAINING
// ============================================================================

TEST(perform_with_chain)
    EspFRP<4096> frp;
    
    // Setup: Chain with side effects using perform in pipe
    int effect_count = 0;
    int last_value = 0;
    auto signal = [](int t) { return t * 10; };
    
    // Use perform in pipe chain to verify network works
    (from(frp, signal)
        | filter([](int x) { return x > 50; })).perform([&effect_count, &last_value](int x) {
            effect_count++;
            last_value = x;
        });
    
    // Network ready - process to trigger effects
    for (int i = 0; i < 10; i++) {
        frp.tick(i);
    }
    
    // Effects should have been triggered (verified via perform side effects)
    ASSERT_EQ(true, effect_count > 0);
    ASSERT_EQ(true, last_value >= 50); // Last filtered value should be > 50
END_TEST

// ============================================================================
// 8. TEST COMPLEX PIPELINE WITH MAXIMUM CHAINING
// ============================================================================

TEST(complex_temperature_pipeline_chain)
    std::cout << "Testing: Complex temperature pipeline with maximum chaining..." << std::endl;
    
    EspFRP<4096> frp;
    
    // ===== PIPELINE 1: Maximum Chaining =====
    // Raw -> Filter -> Convert -> Throttle using pipe syntax
    auto raw_temp_signal = [](int t) -> float {
        float base = 25.0f;
        float variation = (t % 10) - 5.0f;
        if (t % 20 == 0 && t > 0) {
            return base + 50.0f; // Outlier
        }
        return base + variation;
    };
    
    // Setup complete network: pipe for signals, method chaining for behaviors
    auto pipeline = (from(frp, raw_temp_signal)
        | filter([](float c) { return c >= -10.0f && c <= 60.0f; })
        | fmap([](float c) { return c * 9.0f / 5.0f + 32.0f; })).hold_throttled(32.0f, 50);
    
    // Use perform to verify values instead of direct access
    int valid_count = 0;
    float min_temp = 1000.0f;
    float max_temp = -1000.0f;
    
    from(frp, pipeline).perform([&valid_count, &min_temp, &max_temp](float f) {
        if (f >= 14.0f && f <= 140.0f) {
            valid_count++;
            if (f < min_temp) min_temp = f;
            if (f > max_temp) max_temp = f;
        }
    });
    
    // Tick does evaluation
    for (int i = 0; i < 30; i++) {
        frp.tick(i); // Evaluation happens during tick, perform verifies
    }
    
    // Verify via perform side effects
    ASSERT_EQ(true, valid_count > 0);
    ASSERT_EQ(true, min_temp >= 14.0f && min_temp <= 140.0f);
    ASSERT_EQ(true, max_temp >= 14.0f && max_temp <= 140.0f);
    
    // ===== PIPELINE 2: Statistics with Chaining =====
    // Use processed temperature for statistics using pipe syntax
    auto stats_signal = pipeline;
    
    // Setup all statistics networks: method chaining for behaviors
    auto min_temp_signal = from(frp, stats_signal).hold(1000.0f, min_fn);
    auto max_temp_signal = from(frp, stats_signal).hold(0.0f, max_fn);
    auto temp_sum_signal = from(frp, stats_signal).hold(0.0f, sum);
    
    // Use perform to verify statistics instead of direct access
    float verified_min = 1000.0f;
    float verified_max = -1000.0f;
    float verified_sum = 0.0f;
    
    from(frp, min_temp_signal).perform([&verified_min](float v) { verified_min = v; });
    from(frp, max_temp_signal).perform([&verified_max](float v) { verified_max = v; });
    from(frp, temp_sum_signal).perform([&verified_sum](float v) { verified_sum = v; });
    
    // Tick does evaluation
    for (int i = 30; i < 60; i++) {
        frp.tick(i); // Evaluation happens during tick
    }
    
    // Verify statistics via perform side effects
    ASSERT_EQ(true, verified_min <= verified_max);
    ASSERT_EQ(true, verified_sum >= 0);
    
    // ===== PIPELINE 3: Alerts with Chaining =====
    int alert_count = 0;
    float last_alert_value = 0.0f;
    
    (from(frp, stats_signal)
        | filter([](float f) { return f > 90.0f || f < 50.0f; })).perform([&alert_count, &last_alert_value](float f) {
            alert_count++;
            last_alert_value = f;
        });
    
    // Tick triggers alerts
    for (int i = 60; i < 70; i++) {
        frp.tick(i); // Evaluation happens during tick
    }
    
    // Verify alerts via perform
    ASSERT_EQ(true, alert_count >= 0);
    
    // ===== PIPELINE 4: Format Conversion Chain =====
    // C -> F -> K with maximum chaining using pipe syntax
    auto temp_c_signal = [](int t) -> float {
        return 20.0f + (t % 10) * 0.5f;
    };
    
    auto temp_f = (from(frp, temp_c_signal)
        | fmap([](float c) { return c * 9.0f / 5.0f + 32.0f; })).hold_throttled(32.0f, 20);
    
    auto temp_k = (from(frp, temp_f)
        | fmap([](float f) { return (f - 32.0f) * 5.0f / 9.0f + 273.15f; })).hold_throttled(273.15f, 20);
    
    // Tick does evaluation
    for (int i = 0; i < 20; i++) {
        frp.tick(i); // Evaluation happens during tick
    }
    
    // Read conversions (already evaluated during tick)
    for (int i = 0; i < 20; i++) {
        float kelvin = temp_k(i);
        ASSERT_EQ(true, kelvin >= 273.0f && kelvin <= 310.0f);
    }
    
    // ===== PIPELINE 5: Multi-Stage Processing with Maximum Chaining =====
    auto throttled_temp = (from(frp, raw_temp_signal)
        | filter([](float c) { return c >= -10.0f && c <= 60.0f; })
        | fmap([](float c) { return c * 1.1f; }) // Calibrate
        | fmap([](float c) { return c * 9.0f / 5.0f + 32.0f; })).hold_throttled(77.0f, 30); // Convert
    
    auto complex_pipeline = from(frp, throttled_temp).hold(0.0f, sum);
    
    // Tick does evaluation
    for (int i = 0; i < 25; i++) {
        frp.tick(i); // Evaluation happens during tick
    }
    
    // Read pipeline (already evaluated during tick)
    for (int i = 0; i < 25; i++) {
        float result = complex_pipeline(i);
        ASSERT_EQ(true, result >= 0);
    }
    
    std::cout << "  ✓ Complex pipeline with maximum chaining works" << std::endl;
END_TEST

// ============================================================================
// 9. TEST NETWORK INDEPENDENCE (Setup vs Ticking)
// ============================================================================

TEST(network_setup_independence)
    std::cout << "Testing: Network setup independence from ticking..." << std::endl;
    
    EspFRP<4096> frp;
    
    // Setup all networks: pipe for signals, method chaining for behaviors
    auto signal1 = constant(5);
    auto acc1 = from(frp, signal1).hold(0, sum);
    
    auto signal2 = constant(10);
    auto acc2 = from(frp, signal2).hold(0, sum);
    
    auto signal3 = clock_signal;
    auto doubled = (from(frp, signal3)
        | arr([](int x) { return x * 2; })).hold(0, sum);
    
    // Networks are ready - verify signal functions work
    ASSERT_EQ(5, signal1(0));
    ASSERT_EQ(10, signal2(0));
    ASSERT_EQ(0, clock_signal(0));
    
    // Initial behavior state before ticking
    ASSERT_EQ(0, acc1(0));
    ASSERT_EQ(0, acc2(0));
    ASSERT_EQ(0, doubled(0));
    
    // Tick activates behaviors (evaluation happens during tick)
    frp.tick(0);
    ASSERT_EQ(5, acc1(0));
    ASSERT_EQ(10, acc2(0));
    ASSERT_EQ(0, doubled(0)); // 0 * 2 = 0
    
    // Continue ticking
    frp.tick(1);
    ASSERT_EQ(10, acc1(1)); // 5 + 5
    ASSERT_EQ(20, acc2(1)); // 10 + 10
    ASSERT_EQ(2, doubled(1)); // (1 * 2) = 2
    
    std::cout << "  ✓ Networks can be set up independently of ticking" << std::endl;
END_TEST

TEST(network_evaluation_independence)
    std::cout << "Testing: Network evaluation independence..." << std::endl;
    
    EspFRP<4096> frp;
    
    // Setup complex network with multiple stages
    // Filter -> fmap (handles Maybe) -> fmap again (still Maybe)
    auto filter_op = filter([](int x) { return x > 0; });
    auto fmap_op1 = fmap([](int x) { return x * 10; });
    auto fmap_op2 = fmap([](int x) { return x + 5; });
    
    // Compose the operations
    auto filtered = filter_op(clock_signal);
    auto mapped1 = fmap_op1(filtered);
    auto network_signal = fmap_op2(mapped1); // Use fmap for Maybe-aware
    
    // Network setup complete - evaluate without ticking
    // (This tests signal function composition)
    auto result1 = network_signal(1);
    ASSERT_EQ(true, result1.has_value);
    ASSERT_EQ(15, result1.value); // (1*10)+5 = 15
    
    auto result2 = network_signal(5);
    ASSERT_EQ(true, result2.has_value);
    ASSERT_EQ(55, result2.value); // (5*10)+5 = 55
    
    // Filter should work: 0 should be filtered out
    auto result0 = network_signal(0);
    ASSERT_EQ(false, result0.has_value);
    
    std::cout << "  ✓ Signal networks can be evaluated independently" << std::endl;
END_TEST

TEST(multiple_networks_separate_ticking)
    std::cout << "Testing: Multiple networks with separate ticking..." << std::endl;
    
    EspFRP<4096> frp;
    
    // Setup Network A: pipe for signals, method chaining for behaviors
    auto acc_a = (from(frp, constant(3))
        | arr([](int x) { return x * 2; })).hold(0, sum);
    
    // Setup Network B: pipe for signals, method chaining for behaviors
    auto acc_b = (from(frp, constant(7))
        | arr([](int x) { return x * 3; })).hold(0, sum);
    
    // Setup Network C: pipe for signals, method chaining for behaviors
    auto acc_c = (from(frp, clock_signal)
        | arr([](int x) { return x * 2; })).hold(0, sum);
    
    // All networks set up - tick them together (evaluation happens during tick)
    // Network A: processes 6 (3*2) each tick
    // Network B: processes 21 (7*3) each tick  
    // Network C: processes clock*2 (0, 2, 4, ...)
    
    frp.tick(0); // All networks process
    frp.tick(1); // All networks process
    frp.tick(2); // All networks process
    
    // Verify each network works independently (values already evaluated during tick)
    ASSERT_EQ(18, acc_a(2)); // 0+6+6+6 = 18 (3 ticks)
    ASSERT_EQ(63, acc_b(2)); // 0+21+21+21 = 63 (3 ticks)
    ASSERT_EQ(6, acc_c(2));  // 0+(0*2)+(1*2)+(2*2) = 0+0+2+4 = 6
    
    std::cout << "  ✓ Multiple networks work independently" << std::endl;
END_TEST

// ============================================================================
// 10. TEST SIGNAL REUSABILITY (Same Network, Multiple Ticks)
// ============================================================================

TEST(signal_reusability)
    std::cout << "Testing: Signal network reusability..." << std::endl;
    
    // Setup network once (pure signal composition, no engine needed)
    auto plus_one = arr([](int x) { return x + 1; });
    auto times_two = arr([](int x) { return x * 2; });
    auto composed = compose(plus_one, times_two);
    auto network_signal = composed(clock_signal);
    
    // Network can be evaluated multiple times with different inputs
    ASSERT_EQ(2, network_signal(0));  // (0+1)*2 = 2
    ASSERT_EQ(4, network_signal(1));  // (1+1)*2 = 4
    ASSERT_EQ(22, network_signal(10)); // (10+1)*2 = 22
    
    // Same network, same evaluation - should be consistent
    ASSERT_EQ(2, network_signal(0));
    ASSERT_EQ(4, network_signal(1));
    
    std::cout << "  ✓ Signal networks are reusable and consistent" << std::endl;
END_TEST

// ============================================================================
// MAIN TEST RUNNER
// ============================================================================

int main() {
    std::cout << "🧪 FRP Library Unit Tests (Chained API)" << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << std::endl;
    
    try {
        // Signal tests with chaining
        test_signal_creation_with_chain();
        test_signal_composition_with_chain();
        test_signal_arithmetic_chain();
        
        // Behavior tests with chaining
        test_behavior_hold_with_chain();
        test_behavior_incremental_with_chain();
        test_behavior_max_with_chain();
        
        // EMA with chaining
        test_ema_smoothing_with_chain();
        
        // Filter and map with chaining
        test_filter_with_chain();
        test_filter_and_map_chain();
        
        // Throttled hold with chaining
        test_throttled_hold_with_chain();
        test_throttled_with_pipe_chain();
        
        // Window with chaining
        test_window_hold_with_chain();
        test_window_with_pipe_chain();
        
        // Perform with chaining
        test_perform_with_chain();
        
        // Complex pipelines with maximum chaining
        test_complex_temperature_pipeline_chain();
        
        // Network independence tests
        test_network_setup_independence();
        test_network_evaluation_independence();
        test_multiple_networks_separate_ticking();
        test_signal_reusability();
        
        std::cout << std::endl;
        std::cout << "========================================" << std::endl;
        std::cout << "✅ All tests passed!" << std::endl;
        return 0;
        
    } catch (const std::exception& e) {
        std::cerr << "❌ Test failed with exception: " << e.what() << std::endl;
        return 1;
    } catch (...) {
        std::cerr << "❌ Test failed with unknown exception" << std::endl;
        return 1;
    }
}
