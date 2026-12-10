import std;
import kravidb;

namespace {

using kravidb::storage::ClockSweepBufferPool;
using kravidb::storage::DirectoryPageSource;
using kravidb::storage::Field;
using kravidb::storage::Fork;
using kravidb::storage::HeapFile;
using kravidb::storage::NoopWal;
using kravidb::storage::RelFileNode;
using kravidb::storage::Tuple;

constexpr std::uint32_t tablespace = 1;
constexpr std::uint32_t database = 1;
constexpr std::uint32_t students_relation = 1;
constexpr std::uint32_t courses_relation = 2;
constexpr std::uint32_t enrollments_relation = 3;
constexpr std::size_t cache_frames = 64;
constexpr std::size_t default_rows = 1000;

constexpr std::string_view catalog_text =
    "estudiantes\t1\tid:INT:pk\tnombre:VARCHAR\tedad:INT\tpromedio:FLOAT\tactivo:BOOLEAN\n"
    "cursos\t2\tid:INT:pk\tnombre:VARCHAR\tcreditos:INT\n"
    "inscripciones\t3\tid:INT:pk\testudiante_id:INT\tcurso_id:INT\tnota:FLOAT\n";

[[nodiscard]] auto make_student(std::size_t index) -> Tuple {
  const auto identifier = static_cast<std::int64_t>(index + 1);
  const auto edad = static_cast<std::int64_t>(18 + (index % 10));
  const auto promedio = 60.0 + static_cast<double>(index % 40) + 0.5;
  const auto activo = index % 2 == 0;
  return Tuple{std::vector<Field>{
      identifier,
      "Estudiante " + std::to_string(identifier),
      edad,
      promedio,
      activo,
  }};
}

[[nodiscard]] auto make_course(std::size_t index) -> Tuple {
  const auto identifier = static_cast<std::int64_t>(index + 1);
  const auto creditos = static_cast<std::int64_t>(2 + (index % 5));
  return Tuple{std::vector<Field>{
      identifier,
      "Curso " + std::to_string(identifier),
      creditos,
  }};
}

[[nodiscard]] auto make_enrollment(std::size_t index) -> Tuple {
  const auto identifier = static_cast<std::int64_t>(index + 1);
  const auto student_id = static_cast<std::int64_t>(1 + (index % default_rows));
  const auto course_id = static_cast<std::int64_t>(1 + ((index * 7) % default_rows));
  const auto grade = 50.0 + static_cast<double>(index % 50) + 0.25;
  return Tuple{std::vector<Field>{
      identifier,
      student_id,
      course_id,
      grade,
  }};
}

auto seed_table(DirectoryPageSource& source, ClockSweepBufferPool& pool, std::uint32_t relation,
                std::size_t rows, const std::function<Tuple(std::size_t)>& make) -> void {
  const RelFileNode node{.tablespace = tablespace, .database = database, .relation = relation};
  source.truncate(node, Fork::main, 0);
  HeapFile heap{pool, source, node};
  std::vector<std::pair<kravidb::index::Key, kravidb::storage::RowID>> entries;
  entries.reserve(rows);
  for (std::size_t index = 0; index < rows; ++index) {
    const auto tuple = make(index);
    const auto row_id = heap.append(tuple);
    entries.emplace_back(std::get<std::int64_t>(tuple.fields().at(0)), row_id);
  }
  heap.flush();
  source.fsync(node, Fork::main);
  kravidb::index::BTree index{};
  const auto bulk = index.bulk_insert(entries);
  std::cout << "relation=" << relation << " rows=" << rows << " pages=" << heap.page_count()
            << " height=" << bulk.height << " splits=" << bulk.split_events << '\n';
}

}  // namespace

auto main(int argc, char** argv) -> int {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
  const std::filesystem::path data_directory = argc > 1 ? argv[1] : "data";
  std::size_t rows = default_rows;
  if (argc > 2) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    const std::string_view text{argv[2]};
    const auto parsed = std::from_chars(text.begin(), text.end(), rows);
    if (static_cast<int>(parsed.ec) != 0 || parsed.ptr != text.end() || rows == 0) {
      std::cerr << "usage: seed [data-directory] [rows-per-table]\n";
      return 1;
    }
  }

  std::error_code error;
  std::filesystem::create_directories(data_directory, error);
  if (error) {
    std::cerr << "cannot create data directory: " << error.message() << '\n';
    return 1;
  }

  std::ofstream catalog_file{data_directory / "catalog.tsv"};
  if (!catalog_file) {
    std::cerr << "cannot write catalog.tsv\n";
    return 1;
  }
  catalog_file << catalog_text;
  catalog_file.close();

  DirectoryPageSource source{data_directory};
  NoopWal wal;
  ClockSweepBufferPool pool{cache_frames, source, wal};

  seed_table(source, pool, students_relation, rows, make_student);
  seed_table(source, pool, courses_relation, rows, make_course);
  seed_table(source, pool, enrollments_relation, rows, make_enrollment);

  source.fsync_all();
  const auto stats = pool.stats();
  std::cout << "buffer hits=" << stats.hits << " misses=" << stats.misses
            << " writes=" << stats.writes << " evictions=" << stats.evictions << '\n';
  return 0;
}
