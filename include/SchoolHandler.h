#ifndef AA_SCHOOL_HANDLER_H
#define AA_SCHOOL_HANDLER_H

#include <charconv>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "RequestHandler.h"
#include "School.h"
#include "Student.h"
#include "Teacher.h"
#include "sql/school.h"

namespace AA::Server::Request {

class SchoolHandler final : public Handler {
 public:
  using Handler::Handler;

 protected:
  std::string_view entityName() const override { return "school"; }

  nlohmann::json executeImpl(const std::string& action,
                             const nlohmann::json& payload,
                             mysqlpp::Connection& conn) override {
    AA::Data::school repo{conn};

    // Base DataBase CRUD operations
    if (action == "create" || action == "save") {
      return handleCreate(repo, payload);
    }
    if (action == "read" || action == "get") {
      return handleRead(repo, payload);
    }
    if (action == "update") {
      return handleUpdate(repo, payload);
    }
    if (action == "delete" || action == "remove") {
      return handleDelete(repo, payload);
    }

    // School member queries
    if (action == "load_teachers" || action == "get_teachers" ||
        action == "teachers") {
      return handleLoadTeachers(repo, payload);
    }
    if (action == "load_students" || action == "get_students" ||
        action == "students") {
      return handleLoadStudents(repo, payload);
    }

    // Student & teacher school transfers and removals
    if (action == "transfer_student") {
      return handleTransferStudent(repo, payload);
    }
    if (action == "remove_student") {
      return handleRemoveStudent(repo, payload);
    }
    if (action == "transfer_teacher") {
      return handleTransferTeacher(repo, payload);
    }
    if (action == "remove_teacher") {
      return handleRemoveTeacher(repo, payload);
    }

    return error(action, "Unsupported school action: " + action);
  }

 private:
  static AA::School extractSchool(const nlohmann::json& payload) {
    if (payload.contains("school") && payload["school"].is_object()) {
      return payload.at("school").get<AA::School>();
    }
    return payload.get<AA::School>();
  }

  static int parseSchoolIdValue(const nlohmann::json& val) {
    if (val.is_number_integer()) {
      return val.get<int>();
    }
    if (val.is_string()) {
      const std::string s = val.get<std::string>();
      int id = 0;
      const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), id);
      if (ec == std::errc{} && ptr == s.data() + s.size()) {
        return id;
      }
    }
    throw std::invalid_argument("Invalid school_id");
  }

  static int resolveSchoolId(const nlohmann::json& payload,
                             const char* key = "school_id") {
    if (payload.contains(key) && !payload[key].is_null()) {
      return parseSchoolIdValue(payload[key]);
    }
    if (payload.contains("school") && payload["school"].is_object()) {
      const auto& nested = payload.at("school");
      if (nested.contains(key) && !nested[key].is_null()) {
        return parseSchoolIdValue(nested[key]);
      }
    }
    throw std::invalid_argument(std::string{"Missing required field: "} + key);
  }

  // --- Base DataBase CRUD ---

  nlohmann::json handleCreate(AA::Data::school& repo,
                              const nlohmann::json& payload) const {
    const AA::School schoolObj = extractSchool(payload);
    if (!repo.save(schoolObj)) {
      return error("create", "Failed to save school record");
    }

    nlohmann::json result = nlohmann::json::object();
    result["school"] = schoolObj;
    return ok("create", std::move(result));
  }

  nlohmann::json handleRead(AA::Data::school& repo,
                            const nlohmann::json& payload) const {
    const int schoolId = resolveSchoolId(payload);

    AA::School schoolObj{};
    if (!repo.read("school_id", schoolId, schoolObj)) {
      return error("read", "School not found");
    }

    nlohmann::json result = nlohmann::json::object();
    result["school"] = schoolObj;
    return ok("read", std::move(result));
  }

  nlohmann::json handleUpdate(AA::Data::school& repo,
                              const nlohmann::json& payload) const {
    const int schoolId = resolveSchoolId(payload);

    AA::School existing{};
    if (!repo.read("school_id", schoolId, existing)) {
      return error("update", "School not found");
    }

    const AA::School updated = extractSchool(payload);
    if (!repo.update(updated, "school_id", schoolId)) {
      return error("update", "Failed to update school record");
    }

    nlohmann::json result = nlohmann::json::object();
    result["school"] = updated;
    return ok("update", std::move(result));
  }

  nlohmann::json handleDelete(AA::Data::school& repo,
                              const nlohmann::json& payload) const {
    const int schoolId = resolveSchoolId(payload);

    AA::School existing{};
    if (!repo.read("school_id", schoolId, existing)) {
      return error("delete", "School not found");
    }

    if (!repo.remove("school_id", schoolId)) {
      return error("delete", "Failed to delete school record");
    }
    return ok("delete", {{"deleted", true}, {"school_id", schoolId}});
  }

  // --- School Member Queries ---

  nlohmann::json handleLoadTeachers(AA::Data::school& repo,
                                    const nlohmann::json& payload) const {
    const int schoolId = resolveSchoolId(payload);

    std::vector<AA::Teacher> teachers;
    if (!repo.loadTeachersForSchool(schoolId, teachers)) {
      return error("load_teachers", "Failed to load teachers for school");
    }

    nlohmann::json result = nlohmann::json::object();
    result["school_id"] = schoolId;
    result["teachers"] = teachers;
    return ok("load_teachers", std::move(result));
  }

  nlohmann::json handleLoadStudents(AA::Data::school& repo,
                                    const nlohmann::json& payload) const {
    const int schoolId = resolveSchoolId(payload);

    std::vector<AA::Student> students;
    if (!repo.loadStudentsForSchool(schoolId, students)) {
      return error("load_students", "Failed to load students for school");
    }

    nlohmann::json result = nlohmann::json::object();
    result["school_id"] = schoolId;
    result["students"] = students;
    return ok("load_students", std::move(result));
  }

  // --- Student & Teacher Transfers / Removals ---

  nlohmann::json handleTransferStudent(AA::Data::school& repo,
                                       const nlohmann::json& payload) const {
    const std::string studentId =
        requireField<std::string>(payload, "student_id");
    const int newSchoolId = resolveSchoolId(payload, "new_school_id");

    if (!repo.transferStudentSchool(studentId, newSchoolId)) {
      return error("transfer_student",
                   "Failed to transfer student to new school");
    }

    return ok("transfer_student",
              {{"student_id", studentId}, {"new_school_id", newSchoolId}});
  }

  nlohmann::json handleRemoveStudent(AA::Data::school& repo,
                                     const nlohmann::json& payload) const {
    const std::string studentId =
        requireField<std::string>(payload, "student_id");
    const int schoolId = resolveSchoolId(payload);

    if (!repo.removeStudentFromSchoolCompletely(studentId, schoolId)) {
      return error("remove_student",
                   "Failed to remove student from school completely");
    }

    return ok("remove_student",
              {{"student_id", studentId}, {"school_id", schoolId}});
  }

  nlohmann::json handleTransferTeacher(AA::Data::school& repo,
                                       const nlohmann::json& payload) const {
    const std::string teacherId =
        requireField<std::string>(payload, "teacher_id");
    const int newSchoolId = resolveSchoolId(payload, "new_school_id");

    if (!repo.transferTeacherSchool(teacherId, newSchoolId)) {
      return error("transfer_teacher",
                   "Failed to transfer teacher to new school");
    }

    return ok("transfer_teacher",
              {{"teacher_id", teacherId}, {"new_school_id", newSchoolId}});
  }

  nlohmann::json handleRemoveTeacher(AA::Data::school& repo,
                                     const nlohmann::json& payload) const {
    const std::string teacherId =
        requireField<std::string>(payload, "teacher_id");

    if (!repo.removeTeacherFromSchool(teacherId)) {
      return error("remove_teacher", "Failed to remove teacher from school");
    }

    return ok("remove_teacher", {{"teacher_id", teacherId}, {"removed", true}});
  }
};

}  // namespace AA::Server::Request

#endif  // AA_SCHOOL_HANDLER_H
