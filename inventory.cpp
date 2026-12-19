#include "inventory.hpp"

#include <istream>
#include <ostream>
#include <stdexcept>
#include <map>
#include <fstream>

namespace inventory {

void skip_spaces(std::istream& input) {
    while (input.peek() == ' ' || input.peek() == '\n' ||
           input.peek() == '\r' || input.peek() == '\t') {
        input.get();
    }
}

bool valid_number(const std::string& number) {
    if (number.empty() || number.size() > 10 || number[0] == '0') {
        return false;
    }

    for (char c: number) {
        if (c < '0' || c > '9') {
            return false;
        }
    }

    return std::stoll(number) <= 1000000000;
}

Config read_config(std::istream& input) {
    std::string key;
    std::string number;

    skip_spaces(input);

    if (input.get() != '{') {
        throw std::runtime_error("Invalid config");
    }

    skip_spaces(input);

    if (input.get() != '"') {
        throw std::runtime_error("Invalid config");
    }

    std::getline(input, key, '"');

    if (key != "max_stock") {
        throw std::runtime_error("Invalid key");
    }

    skip_spaces(input);

    if (input.get() != ':') {
        throw std::runtime_error("Invalid config");
    }

    skip_spaces(input);

    while (input.peek() >= '0' && input.peek() <= '9') {
        number += char(input.get());
    }

    if (!valid_number(number)) {
        throw std::runtime_error("Invalid max_stock");
    }

    skip_spaces(input);

    if (input.get() != '}') {
        throw std::runtime_error("Invalid config");
    }

    skip_spaces(input);

    if (input.bad() || !input.eof()) {
        throw std::runtime_error("Invalid config");
    }

    return Config{std::stoll(number)};
}

bool valid_name(const std::string& name) {
    if (name.empty() || name.size() > 32) {
        return false;
    }

    for (char c: name) {
        if (!(c >= 'A' && c <= 'Z') &&
            !(c >= '0' && c <= '9') && c != '_') {
            return false;
        }
    }

    return true;
}

std::vector<std::string> split_csv(const std::string& line) {
    std::vector<std::string> fields;
    std::string field;

    for (char c: line) {
        if (c == ',') {
            fields.push_back(field);
            field = "";
        } else {
            field += c;
        }
    }

    fields.push_back(field);

    return fields;
}
Report replay(std::istream& csv, const Config& config) {
    Report report;

    std::map<std::string, std::string> seen;
    std::map<std::string, std::map<std::string, long long>> stock;

    std::string line;
    int line_number = 1;

    std::getline(csv, line);

    if (!line.empty() && line.back() == '\r' && !csv.eof()) {
        line.pop_back();
    }

    if (line != "event_id,op,sku,from,to,qty") {
        throw std::runtime_error("Line 1: Invalid header");
    }

    while (std::getline(csv, line)) {
        line_number++;

        if (!line.empty() && line.back() == '\r' && !csv.eof()) {
            line.pop_back();
        }

        std::string error = "Line " + std::to_string(line_number) + ": ";

        auto fields = split_csv(line);

        if (fields.size() != 6) {
            throw std::runtime_error(error + "Invalid number of fields");
        }

        std::string id = fields[0];
        std::string op = fields[1];
        std::string sku = fields[2];
        std::string from = fields[3];
        std::string to = fields[4];

        if (!valid_name(id) || !valid_name(sku)) {
            throw std::runtime_error(error + "Invalid ID or SKU");
        }

        if (!valid_number(fields[5])) {
            throw std::runtime_error(error + "Invalid quantity");
        }

        long long qty = std::stoll(fields[5]);

        if (op == "RECEIVE") {
            if (!from.empty() || !valid_name(to)) {
                throw std::runtime_error(error + "Invalid RECEIVE");
            }
        } else if (op == "ISSUE") {
            if (!valid_name(from) || !to.empty()) {
                throw std::runtime_error(error + "Invalid ISSUE");
            }
        } else if (op == "MOVE") {
            if (!valid_name(from) || !valid_name(to) || from == to) {
                throw std::runtime_error(error + "Invalid MOVE");
            }
        } else {
            throw std::runtime_error(error + "Unknown operation");
        }

        if (seen.count(id)) {
            if (seen[id] != line) {
                throw std::runtime_error(error + "Conflicting ID " + id);
            }

            report.duplicates++;
            continue;
        }

        if (op == "RECEIVE") {
            if (stock[to][sku] + qty > config.max_stock) {
                throw std::runtime_error(error + id + " Stock limit exceeded");
            }

            stock[to][sku] += qty;
        }

        if (op == "ISSUE") {
            if (stock[from][sku] < qty) {
                throw std::runtime_error(error + id + " Not enough stock");
            }

            stock[from][sku] -= qty;
        }

        if (op == "MOVE") {
            if (stock[from][sku] < qty) {
                throw std::runtime_error(error + id + " Not enough stock");
            }

            if (stock[to][sku] + qty > config.max_stock) {
                throw std::runtime_error(error + id + " Stock limit exceeded");
            }

            stock[from][sku] -= qty;
            stock[to][sku] += qty;
        }

        seen[id] = line;
        report.applied++;
    }

    if (csv.bad() || !csv.eof()) {
        throw std::runtime_error("Cannot read CSV");
    }

    for (const auto& warehouse: stock) {
        for (const auto& item: warehouse.second) {
            if (item.second > 0) {
                report.stock.push_back({
                    warehouse.first,
                    item.first,
                    item.second
                });

                report.total_units += item.second;
            }
        }
    }

    return report;
}

std::string render_json(const Report& report) {
    std::string json = "{\n";

    json += "  \"applied\": " + std::to_string(report.applied) + ",\n";
    json += "  \"duplicates\": " + std::to_string(report.duplicates) + ",\n";
    json += "  \"total_units\": " + std::to_string(report.total_units) + ",\n";
    json += "  \"stock\": [\n";

    for (std::size_t i = 0; i < report.stock.size(); i++) {
        const auto& item = report.stock[i];

        json += "    {";
        json += "\"warehouse\": \"" + item.warehouse + "\", ";
        json += "\"sku\": \"" + item.sku + "\", ";
        json += "\"qty\": " + std::to_string(item.qty);
        json += "}";

        if (i != report.stock.size() - 1) {
            json += ",";
        }

        json += "\n";
    }

    json += "  ]\n}\n";

    return json;
}

int run_with_publisher(const std::filesystem::path& config_path,
                       const std::filesystem::path& events_path,
                       const std::filesystem::path& report_path,
                       ReportPublisher& publisher,
                       std::ostream& errors) {

    std::filesystem::path current_file = config_path;

    try {
        std::ifstream config_file(config_path, std::ios::binary);

        if (!config_file) {
            throw std::runtime_error("Cannot open config file");
        }

        Config config = read_config(config_file);

        current_file = events_path;

        std::ifstream events_file(events_path, std::ios::binary);

        if (!events_file) {
            throw std::runtime_error("Cannot open events file");
        }

        Report report = replay(events_file, config);

        current_file = report_path;

        std::string json = render_json(report);

        publisher.publish(report_path, json);

        return 0;

    } catch (const std::exception& e) {
        errors << current_file.string() << ": " << e.what() << '\n';
        return 1;
    }
}

int run(const std::filesystem::path& config_path,
        const std::filesystem::path& events_path,
        const std::filesystem::path& report_path,
        std::ostream& errors) {
    class FilePublisher: public ReportPublisher {
        public:
            void publish(const std::filesystem::path& destination,
                        std::string_view json) override {

                std::filesystem::path temp = destination;
                temp += ".tmp";

                if (std::filesystem::exists(temp)) {
                    temp += "1";
                }

                std::ofstream file(temp);

                if (!file) {
                    throw std::runtime_error("Cannot open temporary file");
                }

                file << json;
                file.close();

                std::error_code error;

                if (file) {
                    std::filesystem::rename(temp, destination, error);
                }

                if (!file || error) {
                    std::filesystem::remove(temp, error);
                    throw std::runtime_error("Cannot save report");
                }
            }
        };

    FilePublisher publisher;

    return run_with_publisher(config_path, events_path,
                              report_path, publisher, errors);
}

}  // namespace inventory
