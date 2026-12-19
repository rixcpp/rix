/**
 * @file Multipart.cpp
 * @brief Streaming multipart/form-data parsing and file upload management for Rix.
 *
 * @details
 * Implements bounded multipart/form-data parsing using Rix request streaming
 * and the Vix Files domain.
 *
 * This file provides:
 * - Multipart content-type and parameter parsing.
 * - Boundary and per-part header validation.
 * - Incremental request-body consumption with size limits.
 * - Text-field collection and file-part storage.
 * - Generated destination names for uploaded files.
 * - Cleanup of files created during unsuccessful parsing.
 *
 * @par Resource management
 * Parsing enforces configured total-body, part, field, header, and count
 * limits. File payloads are written incrementally rather than retained
 * as complete in-memory objects.
 *
 * @par File ownership
 * The parser removes files it created when parsing fails. After successful
 * parsing, responsibility for the stored files belongs to the caller.
 *
 * @par Security
 * Client-supplied multipart fields, filenames, and content types are
 * untrusted. Generated storage paths do not use the supplied filename.
 * Applications must independently validate uploaded file contents.
 *
 * @see MultipartOptions
 * @see MultipartFile
 * @see MultipartForm
 * @see parse_multipart()
 */

#include <rix/Request.hpp>

#include <vix/files/Files.hpp>
#include <vix/files/Errors.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <random>
#include <string_view>

namespace rix
{
  namespace
  {
    vix::Error malformed(std::string_view message)
    {
      return {malformed_multipart, std::string(message)};
    }

    vix::Error limit(std::string_view message)
    {
      return {multipart_limit_exceeded, std::string(message)};
    }

    bool equal_ci(std::string_view a, std::string_view b)
    {
      if (a.size() != b.size())
        return false;

      for (std::size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
          return false;

      return true;
    }

    std::string_view trim(std::string_view value)
    {
      while (!value.empty() &&
             (value.front() == ' ' || value.front() == '\t'))
        value.remove_prefix(1);

      while (!value.empty() &&
             (value.back() == ' ' || value.back() == '\t'))
        value.remove_suffix(1);

      return value;
    }

    struct Parameter
    {
      std::string name, value;
    };

    vix::Result<std::vector<Parameter>> parameters(std::string_view source)
    {
      std::vector<Parameter> result;

      while (!source.empty())
      {
        if (source.front() != ';')
          return malformed("invalid multipart parameter separator");

        source.remove_prefix(1);
        source = trim(source);

        auto equal = source.find('=');

        if (equal == source.npos)
          return malformed("multipart parameter has no value");

        auto key = trim(source.substr(0, equal));

        if (key.empty() || key.find_first_of(" \t;\r\n") != key.npos)
          return malformed("invalid multipart parameter name");

        source.remove_prefix(equal + 1);
        std::string value;

        if (!source.empty() && source.front() == '"')
        {
          source.remove_prefix(1);
          bool closed = false;

          while (!source.empty())
          {
            char ch = source.front();
            source.remove_prefix(1);

            if (ch == '"')
            {
              closed = true;
              break;
            }

            if (ch == '\\')
            {
              if (source.empty())
                return malformed("invalid quoted multipart parameter");

              ch = source.front();
              source.remove_prefix(1);
            }

            if (static_cast<unsigned char>(ch) < 32 || ch == 127)
              return malformed("invalid multipart parameter value");

            value.push_back(ch);
          }

          if (!closed)
            return malformed("unterminated multipart parameter");

          source = trim(source);

          if (!source.empty() && source.front() != ';')
            return malformed("invalid multipart parameter suffix");
        }
        else
        {
          const auto separator = source.find(';');
          auto raw = trim(source.substr(0, separator));

          if (raw.empty() || raw.find_first_of(" \t\r\n\"", 0) != raw.npos)
            return malformed("invalid multipart parameter value");

          value.assign(raw);
          source = separator == source.npos
                       ? std::string_view{}
                       : source.substr(separator);
        }

        if (std::any_of(
                result.begin(),
                result.end(),
                [key](const Parameter &item)
                {
                  return equal_ci(item.name, key);
                }))
          return malformed("duplicate multipart parameter");

        result.push_back({std::string(key), std::move(value)});
      }

      return result;
    }

    std::optional<std::string_view> find_parameter(
        const std::vector<Parameter> &items,
        std::string_view name)
    {
      for (const auto &item : items)
        if (equal_ci(item.name, name))
          return item.value;

      return std::nullopt;
    }

    struct Reader
    {
      Request &request;
      const MultipartOptions &options;
      std::string bytes;
      std::uint64_t total{};
      bool end{};

      vix::Result<void> pull()
      {
        if (end)
          return malformed("incomplete multipart body");

        std::array<std::byte, 4096> chunk{};
        const auto count = std::min(
            chunk.size(),
            request.stream_chunk_limit());

        if (!count)
          return malformed("multipart requires a streaming route");

        auto received = request.read_body(
            std::span<std::byte>{chunk}.first(count));

        if (!received)
          return received.error();

        auto part = received.take();

        if (part.bytes > options.max_total_bytes - total)
          return limit("multipart total size limit exceeded");

        total += part.bytes;
        bytes.append(
            reinterpret_cast<const char *>(chunk.data()),
            part.bytes);
        end = part.end;

        if (!part.bytes && !end)
          return malformed("multipart read made no progress");

        return vix::Result<void>::success();
      }

      vix::Result<void> need(std::size_t count)
      {
        while (bytes.size() < count)
        {
          auto result = pull();

          if (!result)
            return result.error();
        }

        return vix::Result<void>::success();
      }

      vix::Result<std::string> line(std::size_t maximum)
      {
        for (;;)
        {
          const auto pos = bytes.find("\r\n");

          if (pos != bytes.npos)
          {
            if (pos > maximum)
              return limit("multipart header line limit exceeded");

            std::string result = bytes.substr(0, pos);
            bytes.erase(0, pos + 2);
            return result;
          }

          if (bytes.size() > maximum + 1)
            return limit("multipart header line limit exceeded");

          auto result = pull();

          if (!result)
            return result.error();
        }
      }
    };

    std::string generated_name()
    {
      std::random_device random;
      constexpr char digits[] = "0123456789abcdef";
      std::string name = "rix-upload-";

      for (int i = 0; i < 4; ++i)
      {
        auto value = random();

        for (int j = 0; j < 8; ++j)
        {
          name.push_back(digits[value & 15]);
          value >>= 4;
        }
      }

      return name;
    }

    struct CreatedFiles
    {
      std::vector<std::string> paths;
      std::optional<vix::files::File> active;
      bool committed{};

      ~CreatedFiles()
      {
        if (active)
          (void)active->close();

        if (committed)
          return;

        for (const auto &name : paths)
        {
          auto path = vix::files::Path::from_utf8(name);

          if (path)
            (void)vix::files::remove_file(path.take());
        }
      }
    };

    vix::Result<std::string> create_file(
        std::string_view directory,
        CreatedFiles &created)
    {
      if (directory.empty())
        return malformed("file storage directory is required");

      for (int attempt = 0; attempt < 8; ++attempt)
      {
        std::string path(directory);

        if (path.back() != '/')
          path.push_back('/');

        path += generated_name();

        auto parsed = vix::files::Path::from_utf8(path);

        if (!parsed)
          return parsed.error();

        auto opened = vix::files::open(
            parsed.take(),
            vix::files::OpenOptions::create_new(
                vix::files::FileAccess::write));

        if (opened)
        {
          created.active.emplace(opened.take());
          created.paths.push_back(path);
          return path;
        }

        if (opened.error().identity() != vix::files::errors::already_exists ||
            attempt == 7)
          return opened.error();
      }

      return malformed("unable to allocate multipart file");
    }

    vix::Result<void> write_file(
        vix::files::File &file,
        std::string_view bytes)
    {
      std::size_t offset = 0;

      while (offset < bytes.size())
      {
        auto written = file.write_some(
            std::as_bytes(
                std::span(
                    bytes.data() + offset,
                    bytes.size() - offset)));

        if (!written)
          return written.error();

        if (!written.value())
          return malformed("multipart file write made no progress");

        offset += written.take();
      }

      return vix::Result<void>::success();
    }
  }

  vix::Result<MultipartForm> parse_multipart(
      Request &request,
      const MultipartOptions &options)
  {
    if (!request.streaming())
      return malformed("multipart requires a streaming route");

    if (!options.max_total_bytes ||
        !options.max_part_bytes ||
        !options.max_field_bytes ||
        !options.max_parts ||
        !options.max_header_bytes)
      return malformed("multipart limits must be positive");

    auto content_type = trim(request.header("Content-Type"));
    constexpr std::string_view media_type = "multipart/form-data";

    if (content_type.size() < media_type.size() ||
        !equal_ci(content_type.substr(0, media_type.size()), media_type))
      return malformed("expected multipart/form-data");

    auto parsed = parameters(content_type.substr(media_type.size()));

    if (!parsed)
      return parsed.error();

    auto boundary = find_parameter(parsed.value(), "boundary");

    if (!boundary ||
        boundary->empty() ||
        boundary->size() > 70 ||
        boundary->back() == ' ' ||
        std::any_of(
            boundary->begin(),
            boundary->end(),
            [](unsigned char ch)
            {
              return ch < 33 || ch > 126 || ch == '"' || ch == '\\';
            }))
      return malformed("invalid multipart boundary");

    Reader reader{request, options};
    CreatedFiles created;
    MultipartForm form;

    const std::string first = "--" + std::string(*boundary);
    const std::string marker = "\r\n" + first;

    auto initial = reader.line(options.max_header_bytes);

    if (!initial)
      return initial.error();

    if (initial.value() == first + "--")
    {
      while (!reader.end)
      {
        auto result = reader.pull();

        if (!result)
          return result.error();
      }

      if (!reader.bytes.empty() && reader.bytes != "\r\n")
        return malformed("unexpected multipart epilogue");

      created.committed = true;
      return form;
    }

    if (initial.value() != first)
      return malformed("missing initial multipart boundary");

    for (;;)
    {
      if (form.fields.size() + form.files.size() >= options.max_parts)
        return limit("multipart part count limit exceeded");

      std::string name, filename, content;
      bool has_disposition = false, has_filename = false;
      std::size_t header_bytes = 0;

      for (;;)
      {
        auto line = reader.line(options.max_header_bytes);

        if (!line)
          return line.error();

        header_bytes += line.value().size() + 2;

        if (header_bytes > options.max_header_bytes)
          return limit("multipart part header limit exceeded");

        if (line.value().empty())
          break;

        const auto colon = line.value().find(':');

        if (colon == std::string::npos)
          return malformed("invalid multipart header");

        const auto key = std::string_view(line.value()).substr(0, colon);
        const auto value = trim(
            std::string_view(line.value()).substr(colon + 1));

        if (equal_ci(key, "Content-Disposition"))
        {
          if (has_disposition ||
              value.size() < 9 ||
              !equal_ci(value.substr(0, 9), "form-data"))
            return malformed("invalid multipart disposition");

          auto args = parameters(value.substr(9));

          if (!args)
            return args.error();

          auto field = find_parameter(args.value(), "name");

          if (!field || field->empty())
            return malformed("multipart part has no field name");

          name = *field;

          if (auto file = find_parameter(args.value(), "filename"))
          {
            filename = *file;
            has_filename = true;
          }

          has_disposition = true;
        }
        else if (equal_ci(key, "Content-Type"))
        {
          if (!content.empty() ||
              value.empty() ||
              value.find_first_of("\r\n") != value.npos)
            return malformed("invalid multipart content type");

          content = value;
        }
      }

      if (!has_disposition)
        return malformed("multipart part has no disposition");

      if (has_filename &&
          (filename.find_first_of("/\\") != filename.npos ||
           filename == "." ||
           filename == ".."))
        return malformed("invalid multipart filename");

      if (has_filename && form.files.size() >= options.max_files)
        return limit("multipart file count limit exceeded");

      MultipartFile file_info{
          name,
          filename,
          content.empty() ? "application/octet-stream" : content};

      if (has_filename)
      {
        auto path = create_file(options.storage_directory, created);

        if (!path)
          return path.error();

        file_info.path = path.take();
      }

      std::string field;
      std::uint64_t part_bytes = 0;

      auto emit = [&](std::string_view data) -> vix::Result<void>
      {
        if (data.size() > options.max_part_bytes - part_bytes)
          return limit("multipart part size limit exceeded");

        part_bytes += data.size();

        if (has_filename)
          return write_file(*created.active, data);

        if (data.size() > options.max_field_bytes - field.size())
          return limit("multipart field size limit exceeded");

        field.append(data);
        return vix::Result<void>::success();
      };

      bool final = false;

      for (;;)
      {
        auto found = reader.bytes.find(marker);

        if (found != std::string::npos)
        {
          auto needed = reader.need(found + marker.size() + 2);

          if (!needed)
            return needed.error();

          const auto suffix = std::string_view(reader.bytes).substr(found + marker.size(), 2);

          if (suffix == "\r\n" || suffix == "--")
          {
            auto result = emit(
                std::string_view(reader.bytes).substr(0, found));

            if (!result)
              return result.error();

            final = suffix == "--";
            reader.bytes.erase(0, found + marker.size() + 2);
            break;
          }

          auto result = emit(
              std::string_view(reader.bytes).substr(0, found + 1));

          if (!result)
            return result.error();

          reader.bytes.erase(0, found + 1);
          continue;
        }

        if (reader.bytes.size() >= marker.size())
        {
          const auto size = reader.bytes.size() - marker.size() + 1;
          auto result = emit(
              std::string_view(reader.bytes).substr(0, size));

          if (!result)
            return result.error();

          reader.bytes.erase(0, size);
        }

        auto result = reader.pull();

        if (!result)
          return result.error();
      }

      if (has_filename)
      {
        auto flushed = created.active->flush();

        if (!flushed)
          return flushed.error();

        auto closed = created.active->close();

        if (!closed)
          return closed.error();

        created.active.reset();
        file_info.size = part_bytes;
        form.files.push_back(std::move(file_info));
      }
      else
        form.fields.emplace_back(std::move(name), std::move(field));

      if (!final)
        continue;

      while (!reader.end)
      {
        auto result = reader.pull();

        if (!result)
          return result.error();
      }

      if (!reader.bytes.empty() && reader.bytes != "\r\n")
        return malformed("unexpected multipart epilogue");

      created.committed = true;
      return form;
    }
  }

} // namespace rix
