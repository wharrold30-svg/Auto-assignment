#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

#include "Date.h"
#include "Gradebook.h"
#include "OpenTest.h"
#include "School.h"
#include "Teacher.h"
#include "Test.h"
#include "TimerManager.h"

class TimerManagerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // Setup code before each test if needed
  }

  void TearDown() override {
    // Cleanup code after each test if needed
  }
};

// ============================================================================
// 1. TEST: Basic Timer Scheduling & Expiration Trigger
// ============================================================================

TEST_F(TimerManagerTest, BasicExpirationTest) {
  std::cout << "\n--------------------------------------------------\n";
  std::cout
      << "[TEST PART] Testing: Basic Timer Scheduling & Expiration Trigger\n";

  std::atomic<bool> callback_fired{false};
  int received_open_test_id = -1;
  std::string received_test_id = "";

  auto mock_signal = [&](const AA::OpenTest& open_test, AA::Test&) {
    received_open_test_id = open_test.getID();
    received_test_id = open_test.getTestID();
    callback_fired.store(true);
  };

  TimerManager manager([]() { return std::chrono::system_clock::now(); },
                       mock_signal);

  AA::Gradebook gb;
  gb.setName("MainGradebook2026");

  AA::School school("Oakridge High", "123 Education Lane", gb);
  AA::Teacher teacher("Smith", "John", "T1", "john.smith@school.com", school);
  AA::Test test("Math Midterm", teacher, "id", 100);

  // Set due date 1 second in the future
  auto now_t = std::time(nullptr);
  DT::Date creation_date;
  creation_date.setTM(*std::localtime(&now_t));

  auto due_t = now_t + 1;
  DT::Date due_date;
  due_date.setTM(*std::localtime(&due_t));

  AA::OpenTest open_test(101, test.getTestID(), teacher.getTeacherID(),
                         creation_date, due_date, 60, "open");

  manager.scheduleTest(open_test, test);

  // Wait for the timer thread / thread pool to process expiration
  int attempts = 0;
  while (!callback_fired.load() && attempts < 30) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    attempts++;
  }

  EXPECT_TRUE(callback_fired.load())
      << "[FAILED] Basic Expiration: Callback failed to fire!";
  EXPECT_EQ(received_open_test_id, 101)
      << "[FAILED] Basic Expiration: OpenTest ID mismatch!";
  EXPECT_EQ(received_test_id, test.getTestID())
      << "[FAILED] Basic Expiration: Test ID mismatch!";

  std::cout << "[PASS] Basic Expiration Test passed successfully!\n";
  std::cout << "[STATUS] Test execution finished.\n";
  std::cout << "--------------------------------------------------\n";
}

// ============================================================================
// 2. TEST: Dynamic Reset with a Sooner Timer
// ============================================================================

TEST_F(TimerManagerTest, DynamicResetShorterTimerTest) {
  std::cout << "\n--------------------------------------------------\n";
  std::cout << "[TEST PART] Testing: Dynamic Reset when a shorter/sooner timer "
               "is injected\n";

  std::vector<int> triggered_open_test_ids;
  std::mutex test_mtx;

  auto mock_signal = [&](const AA::OpenTest& open_test, AA::Test&) {
    std::lock_guard<std::mutex> lock(test_mtx);
    triggered_open_test_ids.push_back(open_test.getID());
  };

  TimerManager manager([]() { return std::chrono::system_clock::now(); },
                       mock_signal);

  auto make_date = [](int offset_seconds) {
    auto t = std::time(nullptr) + offset_seconds;
    std::tm* tm_ptr = std::localtime(&t);
    DT::Date d;
    d.setTM(*tm_ptr);
    return d;
  };

  AA::Gradebook gb;
  gb.setName("MainGradebook2026");

  AA::School school("Oakridge High", "District 4", gb);
  AA::Teacher teacher("Smith", "John", "T1", "john.smith@school.com", school);

  // 1. Schedule long test (e.g., 3 seconds out)
  AA::Test long_test("Final Exam", teacher, "id1", 100);
  AA::OpenTest long_open_test(201, long_test.getTestID(),
                              teacher.getTeacherID(), make_date(0),
                              make_date(3), 90, "open");
  manager.scheduleTest(long_open_test, long_test);

  // Let worker thread pick up the 3-second timer and enter cv.wait_until()
  std::this_thread::sleep_for(std::chrono::milliseconds(200));

  // 2. Schedule shorter test (1 second out - should reset wait)
  AA::Test short_test("Pop Quiz", teacher, "id2", 50);
  AA::OpenTest short_open_test(202, short_test.getTestID(),
                               teacher.getTeacherID(), make_date(0),
                               make_date(1), 15, "open");
  manager.scheduleTest(short_open_test, short_test);

  // Polling loop to safely wait for both callbacks to complete execution via
  // thread pool
  int attempts = 0;
  while (attempts < 40) {
    {
      std::lock_guard<std::mutex> lock(test_mtx);
      if (triggered_open_test_ids.size() >= 2) break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    attempts++;
  }

  {
    std::lock_guard<std::mutex> lock(test_mtx);
    ASSERT_GE(triggered_open_test_ids.size(), 2)
        << "[FAILED] Dynamic Reset: Did not trigger both events!";
    EXPECT_EQ(triggered_open_test_ids[0], 202)
        << "[FAILED] Dynamic Reset: Shorter timer failed to trigger first!";
  }

  std::cout << "[PASS] Dynamic Reset Test passed successfully!\n";
  std::cout << "[STATUS] Test execution finished.\n";
  std::cout << "--------------------------------------------------\n";
}

// ============================================================================
// 3. TEST: Injected Mock Clock (Controlled Time Progression)
// ============================================================================

TEST_F(TimerManagerTest, MockClockControlTest) {
  std::cout << "\n--------------------------------------------------\n";
  std::cout << "[TEST PART] Testing: Injected Mock Clock for deterministic "
               "time control\n";

  auto mock_now = std::chrono::system_clock::now();
  std::atomic<bool> callback_fired{false};

  auto mock_signal = [&](const AA::OpenTest&, AA::Test&) {
    callback_fired.store(true);
  };

  TimerManager manager([&mock_now]() { return mock_now; }, mock_signal);

  AA::Gradebook gb;
  gb.setName("MainGradebook2026");

  AA::School school("Oakridge High", "District 4", gb);
  AA::Teacher teacher("Smith", "John", "T1", "john.smith@school.com", school);
  AA::Test future_test("Project Due", teacher, "id3", 100);

  std::time_t now_c = std::chrono::system_clock::to_time_t(mock_now);
  DT::Date creation_date;
  creation_date.setTM(*std::localtime(&now_c));

  auto future_time = mock_now + std::chrono::hours(1);
  std::time_t ft_c = std::chrono::system_clock::to_time_t(future_time);
  DT::Date due_date;
  due_date.setTM(*std::localtime(&ft_c));

  AA::OpenTest future_open_test(301, future_test.getTestID(),
                                teacher.getTeacherID(), creation_date, due_date,
                                120, "open");

  manager.scheduleTest(future_open_test, future_test);

  // Verify it hasn't fired prematurely
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  EXPECT_FALSE(callback_fired.load())
      << "[FAILED] Mock Clock: Timer fired prematurely!";

  // Fast-forward mock clock past the due time
  mock_now += std::chrono::hours(2);

  // Explicitly notify the manager so the timer thread wakes up and evaluates
  // the new mock time
  manager.notify();

  // Wait a brief moment for the worker thread and thread pool to process the
  // task
  int attempts = 0;
  while (!callback_fired.load() && attempts < 30) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    attempts++;
  }

  EXPECT_TRUE(callback_fired.load()) << "[FAILED] Mock Clock: Timer failed to "
                                        "fire after mock clock was advanced!";

  std::cout << "[PASS] Mock Clock Control Test passed successfully! Time "
               "fast-forwarded deterministically.\n";
  std::cout << "[STATUS] Test execution finished.\n";
  std::cout << "--------------------------------------------------\n";
}
