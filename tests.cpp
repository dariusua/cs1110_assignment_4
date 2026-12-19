#include "inventory.hpp"

#include <exception>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <fstream>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void accepts_config_with_whitespace() {
    std::istringstream input("{\n  \"max_stock\" : 5\n}\n");
    require(inventory::read_config(input).max_stock == 5, "max_stock should be 5");
}

void repeats_do_not_apply_twice() {
    std::istringstream journal(
        "event_id,op,sku,from,to,qty\r\n"
        "E1,RECEIVE,SCOPE,,LAB_A,4\r\n"
        "E2,ISSUE,SCOPE,LAB_A,,3\r\n"
        "E2,ISSUE,SCOPE,LAB_A,,3");
    const auto report = inventory::replay(journal, {5});
    require(report.applied == 2, "expected two applied events");
    require(report.duplicates == 1, "expected one duplicate");
    require(report.total_units == 1, "expected one unit across all warehouses");
    require(report.stock.size() == 1, "expected one stock entry");
    const auto& entry = report.stock.front();
    require(entry.warehouse == "LAB_A" && entry.sku == "SCOPE" && entry.qty == 1,
            "expected one SCOPE at LAB_A");
}

void exact_limit() {
    std::istringstream csv(
        "event_id,op,sku,from,to,qty\n"
        "E1,RECEIVE,PC,,A,10\n"
    );

    auto report = inventory::replay(csv, {10});

    require(report.applied == 1, "Expected one event");
    require(report.total_units == 10, "Expected 10 units");
}

void limit_exceeded() {
    std::istringstream csv(
        "event_id,op,sku,from,to,qty\n"
        "E1,RECEIVE,PC,,A,11\n"
    );

    bool error = false;

    try {
        inventory::replay(csv, {10});
    } catch (const std::runtime_error&) {
        error = true;
    }

    require(error, "Expected stock limit error");
}

void issue_too_many() {
    std::istringstream csv(
        "event_id,op,sku,from,to,qty\n"
        "E1,RECEIVE,PC,,A,5\n"
        "E2,ISSUE,PC,A,,6\n"
    );

    bool error = false;

    try {
        inventory::replay(csv, {10});
    } catch (const std::runtime_error&) {
        error = true;
    }

    require(error, "Expected insufficient stock error");
}

void conflicting_id() {
    std::istringstream csv(
        "event_id,op,sku,from,to,qty\n"
        "E1,RECEIVE,PC,,A,5\n"
        "E1,RECEIVE,PC,,A,6\n"
    );

    bool error = false;

    try {
        inventory::replay(csv, {20});
    } catch (const std::runtime_error&) {
        error = true;
    }

    require(error, "Expected ID conflict");
}

void sorted_stock() {
    std::istringstream csv(
        "event_id,op,sku,from,to,qty\n"
        "E1,RECEIVE,PC,,B,3\n"
        "E2,RECEIVE,PC,,A,5\n"
        "E3,RECEIVE,MONITOR,,A,2\n"
    );

    auto report = inventory::replay(csv, {10});

    require(report.stock.size() == 3, "Expected three entries");
    require(report.stock[0].warehouse == "A", "Wrong warehouse");
    require(report.stock[0].sku == "MONITOR", "Wrong first SKU");
    require(report.stock[1].sku == "PC", "Wrong second SKU");
    require(report.stock[2].warehouse == "B", "Wrong last warehouse");
}

void large_total() {
    std::istringstream csv(
        "event_id,op,sku,from,to,qty\n"
        "E1,RECEIVE,PC,,A,1000000000\n"
        "E2,RECEIVE,PC,,B,1000000000\n"
        "E3,RECEIVE,PC,,C,1000000000\n"
    );

    auto report = inventory::replay(csv, {1000000000});

    require(report.total_units == 3000000000LL, "Wrong total");
}

void write_file(const std::string& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary);
    file << text;
    file.close();

    require(bool(file), "Cannot write test file");
}

std::string read_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    require(bool(file), "Cannot read test file");

    std::ostringstream text;
    text << file.rdbuf();

    return text.str();
}

void replace_report() {
    write_file("test_config.json", "{\"max_stock\":10}");

    write_file("test_events.csv",
        "event_id,op,sku,from,to,qty\n"
        "E1,RECEIVE,PC,,A,5\n"
    );

    write_file("test_report.json", "OLD REPORT");

    std::ostringstream errors;

    int result = inventory::run("test_config.json", "test_events.csv",
                                "test_report.json", errors);

    require(result == 0, "Expected success");

    std::string report = read_file("test_report.json");

    require(!report.empty() && report != "OLD REPORT", "Invalid report");
}

void missing_file() {
    write_file("test_config.json", "{\"max_stock\":10}");
    write_file("test_report.json", "OLD REPORT");

    std::ostringstream errors;

    int result = inventory::run("test_config.json", "missing_events.csv",
                                "test_report.json", errors);

    require(result == 1, "Expected error");

    require(read_file("test_report.json") == "OLD REPORT",
            "Report was changed");
}

void invalid_last_line() {
    write_file("test_config.json", "{\"max_stock\":10}");

    write_file("test_events.csv",
        "event_id,op,sku,from,to,qty\n"
        "E1,RECEIVE,PC,,A,5\n"
        "E2,ISSUE,PC,A,,10\n"
    );

    write_file("test_report.json", "OLD REPORT\r\n");

    std::ostringstream errors;

    int result = inventory::run("test_config.json", "test_events.csv",
                                "test_report.json", errors);

    require(result == 1, "Expected error");

    require(read_file("test_report.json") == "OLD REPORT\r\n",
            "Report was changed");

    require(errors.str().find("E2") != std::string::npos,
            "Missing event ID");
}

class TestPublisher: public inventory::ReportPublisher {
public:
    int calls = 0;
    bool fail = false;

    void publish(const std::filesystem::path&, std::string_view) override {
        calls++;

        if (fail) {
            throw std::runtime_error("Write failed");
        }
    }
};

void publisher_success() {
    write_file("test_config.json", "{\"max_stock\":10}");

    write_file("test_events.csv",
        "event_id,op,sku,from,to,qty\n"
        "E1,RECEIVE,PC,,A,5\n"
    );

    TestPublisher publisher;
    std::ostringstream errors;

    int result = inventory::run_with_publisher(
        "test_config.json", "test_events.csv",
        "test_report.json", publisher, errors
    );

    require(result == 0, "Expected success");
    require(publisher.calls == 1, "Expected one call");
}

void publisher_invalid() {
    write_file("test_config.json", "{\"max_stock\":10}");

    write_file("test_events.csv",
        "event_id,op,sku,from,to,qty\n"
        "E1,ISSUE,PC,A,,5\n"
    );

    TestPublisher publisher;
    std::ostringstream errors;

    int result = inventory::run_with_publisher(
        "test_config.json", "test_events.csv",
        "test_report.json", publisher, errors
    );

    require(result == 1, "Expected error");
    require(publisher.calls == 0, "Expected zero calls");
}

void publisher_failure() {
    write_file("test_config.json", "{\"max_stock\":10}");

    write_file("test_events.csv",
        "event_id,op,sku,from,to,qty\n"
        "E1,RECEIVE,PC,,A,5\n"
    );

    TestPublisher publisher;
    publisher.fail = true;

    std::ostringstream errors;

    int result = inventory::run_with_publisher(
        "test_config.json", "test_events.csv",
        "test_report.json", publisher, errors
    );

    require(result == 1, "Expected error");
    require(publisher.calls == 1, "Expected one call");
    require(errors.str().find("Write failed") != std::string::npos,
            "Missing error message");
    require(errors.str().find("test_report.json") != std::string::npos,
            "Missing report path");
}


// TODO: Add unit tests, file tests and a test double for ReportPublisher.

}  // namespace

int main() {
    const struct Test {
        const char* name;
        void (*run)();
    } tests[] = {
        {"configuration accepts whitespace", accepts_config_with_whitespace},
        {"repeated events applied once", repeats_do_not_apply_twice},
        {"exact limit", exact_limit},
        {"limit exceeded", limit_exceeded},
        {"issue too many", issue_too_many},
        {"conflicting id", conflicting_id},
        {"sorted stock", sorted_stock},
        {"large total", large_total},
        {"replace report", replace_report},
        {"missing file", missing_file},
        {"invalid last line", invalid_last_line},
        {"publisher success", publisher_success},
        {"publisher invalid", publisher_invalid},
        {"publisher failure", publisher_failure},
    };
    
    int failed = 0;
    for (const auto& test : tests) {
        try {
            test.run();
        } catch (const std::exception& error) {
            ++failed;
            std::cerr << "FAIL " << test.name << ": " << error.what() << '\n';
        }
    }
    return failed == 0 ? 0 : 1;
}
