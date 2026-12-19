#if !defined(RIX_MULTIPART_HPP)
#define RIX_MULTIPART_HPP

/**
 * @file Multipart.hpp
 * @brief Bounded multipart/form-data parsing and file upload support.
 *
 * @details
 * Defines the public types and parsing interface used to process
 * HTTP multipart/form-data request bodies in Rix.
 *
 * Multipart form data allows a single HTTP request to carry
 * multiple independent parts, including text fields and
 * uploaded files.
 *
 * This header provides:
 * - MultipartOptions: Resource limits and upload storage settings.
 * - MultipartFile: Metadata describing a stored uploaded file.
 * - MultipartForm: Collection of parsed fields and files.
 * - parse_multipart(): Parses one streaming request body.
 *
 * @par Resource management
 * Multipart parsing uses configurable limits for total data
 * size, individual parts, text fields, part counts, uploaded
 * files, and header data.
 *
 * These limits help applications bound the resources consumed
 * by untrusted HTTP requests.
 *
 * @par File security
 * Uploaded filenames are untrusted client-provided metadata.
 *
 * Rix generates unpredictable storage names within a trusted
 * directory rather than constructing storage paths from
 * uploaded filenames.
 *
 * Applications must not treat client-provided filenames as
 * trusted filesystem paths.
 *
 * @par File ownership
 * A successful parse transfers responsibility for stored
 * uploaded files to the caller.
 *
 * A failed parse does not leave uploaded files behind.
 *
 * @note
 * Multipart parsing is intended for streaming request bodies.
 * It is distinct from JSON request-body parsing.
 *
 * @see MultipartOptions
 * @see MultipartFile
 * @see MultipartForm
 * @see parse_multipart()
 */

#include <vix/Error.hpp>
#include <vix/Result.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rix
{
  class Request;

  /**
   * @brief Error identity for malformed multipart input.
   *
   * @details
   * Identifies the multipart error category associated with
   * invalid or malformed multipart request data.
   *
   * The error belongs to the "rix.multipart" domain
   * and has identity value 1.
   *
   * @see parse_multipart()
   */
  inline constexpr auto malformed_multipart =
      vix::ErrorIdentity::define<"rix.multipart">(1);

  /**
   * @brief Error identity for exceeded multipart resource limits.
   *
   * @details
   * Identifies the multipart error category associated with
   * input exceeding configured parsing resource limits.
   *
   * The error belongs to the "rix.multipart" domain
   * and has identity value 2.
   *
   * @see MultipartOptions
   * @see parse_multipart()
   */
  inline constexpr auto multipart_limit_exceeded =
      vix::ErrorIdentity::define<"rix.multipart">(2);

  /**
   * @brief Configures multipart parsing and upload resource limits.
   *
   * @details
   * MultipartOptions specifies the storage directory used for
   * uploaded files and the resource limits applied while
   * processing multipart/form-data requests.
   *
   * Each limit is intended to prevent an individual request
   * from consuming excessive memory, disk space, or parsing
   * resources.
   *
   * @par Default configuration
   * - Storage directory: empty.
   * - Maximum total bytes: 64 MiB.
   * - Maximum part bytes: 32 MiB.
   * - Maximum field bytes: 64 KiB.
   * - Maximum parts: 32.
   * - Maximum files: 8.
   * - Maximum header bytes: 8192.
   *
   * @par Upload storage
   * A trusted storage directory must be configured when
   * uploaded file parts are accepted.
   *
   * Rix creates unpredictable names for uploaded files
   * within this directory.
   *
   * The client-provided filename is never used directly
   * as the storage path.
   *
   * @par Example
   * @code{.cpp}
   * rix::MultipartOptions options;
   *
   * options.storage_directory = "/var/lib/myapp/uploads";
   * options.max_total_bytes = 16 * 1024 * 1024;
   * options.max_part_bytes = 8 * 1024 * 1024;
   * options.max_field_bytes = 16 * 1024;
   * options.max_parts = 16;
   * options.max_files = 4;
   * @endcode
   *
   * @warning
   * The storage directory must be trusted and appropriately
   * protected by filesystem permissions.
   *
   * Upload size limits do not replace application-level
   * content validation, authorization, or storage quotas.
   *
   * @see MultipartFile
   * @see parse_multipart()
   */
  struct MultipartOptions
  {
    /**
     * @brief Trusted directory for storing uploaded files.
     *
     * @details
     * Specifies the filesystem directory in which Rix
     * creates files for uploaded multipart file parts.
     *
     * This directory is required when file uploads
     * are accepted.
     *
     * Rix generates unpredictable names for stored files.
     * Client-provided filenames are not used as paths.
     *
     * Defaults to an empty string.
     *
     * @warning
     * Applications should configure a directory with
     * restricted filesystem permissions and suitable
     * storage capacity.
     *
     * @see MultipartFile::path
     */
    std::string storage_directory;

    /**
     * @brief Maximum total size of multipart request data.
     *
     * @details
     * Configures the aggregate multipart data limit,
     * expressed in bytes.
     *
     * This limit is intended to bound the total amount
     * of multipart input accepted during parsing.
     *
     * Defaults to 67108864 bytes (64 MiB).
     *
     * @see max_part_bytes
     * @see multipart_limit_exceeded
     */
    std::uint64_t max_total_bytes{64 * 1024 * 1024};

    /**
     * @brief Maximum permitted size of an individual part.
     *
     * @details
     * Configures the size limit for an individual
     * multipart part, expressed in bytes.
     *
     * Defaults to 33554432 bytes (32 MiB).
     *
     * @note
     * This limit is distinct from the aggregate
     * multipart request size limit.
     *
     * @see max_total_bytes
     */
    std::uint64_t max_part_bytes{32 * 1024 * 1024};

    /**
     * @brief Maximum permitted size of a text field.
     *
     * @details
     * Configures the amount of data permitted for
     * a multipart text field, expressed in bytes.
     *
     * Defaults to 65536 bytes (64 KiB).
     *
     * This limit allows applications to handle file
     * uploads without permitting unbounded text fields.
     *
     * @see MultipartForm::fields
     */
    std::size_t max_field_bytes{64 * 1024};

    /**
     * @brief Maximum number of multipart parts.
     *
     * @details
     * Configures the maximum number of parts accepted
     * within a multipart request.
     *
     * A multipart form may contain both ordinary fields
     * and uploaded file parts.
     *
     * Defaults to 32.
     *
     * @see max_files
     */
    std::size_t max_parts{32};

    /**
     * @brief Maximum number of uploaded files.
     *
     * @details
     * Configures the maximum number of file parts
     * accepted during multipart parsing.
     *
     * Defaults to 8.
     *
     * @note
     * This limit is separate from the maximum total
     * multipart part count.
     *
     * @see max_parts
     * @see MultipartForm::files
     */
    std::size_t max_files{8};

    /**
     * @brief Maximum permitted multipart header data size.
     *
     * @details
     * Configures the header size limit used by the
     * multipart parser, expressed in bytes.
     *
     * Multipart parts contain header information such
     * as Content-Disposition and Content-Type.
     *
     * Defaults to 8192 bytes (8 KiB).
     *
     * @note
     * This is a multipart parsing limit, not the
     * general HTTP server header limit.
     */
    std::size_t max_header_bytes{8192};
  };

  /**
   * @brief Describes an uploaded file stored on disk.
   *
   * @details
   * MultipartFile contains metadata associated with a
   * file part received through multipart/form-data.
   *
   * The structure records:
   * - The form field name.
   * - The filename supplied by the client.
   * - The declared content type.
   * - The server-side storage path.
   * - The uploaded file size.
   *
   * @par Trust boundaries
   * Client-supplied metadata, including filenames and
   * content types, must be treated as untrusted.
   *
   * Applications must not use these values as proof
   * of a file's identity, content, or safety.
   *
   * @par Ownership
   * After successful multipart parsing, the caller
   * is responsible for the stored file.
   *
   * The caller must decide whether to retain, move,
   * process, or remove the file.
   *
   * @warning
   * The filename property must never be used directly
   * as a filesystem destination path.
   *
   * @see MultipartForm
   * @see MultipartOptions
   */
  struct MultipartFile
  {
    /**
     * @brief Name of the associated multipart form field.
     *
     * @details
     * Identifies the form field through which the file
     * was submitted.
     *
     * This name originates from multipart request data
     * and should be validated when used to select
     * application behavior.
     */
    std::string field_name;

    /**
     * @brief Original filename supplied by the client.
     *
     * @details
     * Contains the filename metadata provided in
     * the multipart request.
     *
     * This value is not a trusted filesystem path.
     *
     * It may be used for display or application metadata
     * only after appropriate validation and escaping.
     *
     * @warning
     * Never use this value directly as a storage path.
     *
     * @see path
     */
    std::string filename;

    /**
     * @brief Content type declared for the uploaded file.
     *
     * @details
     * Stores the media type supplied in the multipart
     * file part, when available.
     *
     * Example values include:
     * - image/png
     * - application/pdf
     * - text/plain
     *
     * @warning
     * A declared content type does not establish the
     * actual format or safety of uploaded data.
     *
     * Applications requiring content verification
     * must inspect the file independently.
     */
    std::string content_type;

    /**
     * @brief Server-side path of the stored uploaded file.
     *
     * @details
     * Contains the filesystem path assigned to the
     * uploaded file by the multipart parser.
     *
     * Rix creates unpredictable file names within
     * the configured trusted storage directory.
     *
     * After a successful parse, the caller owns
     * the stored file and is responsible for its
     * subsequent lifecycle.
     *
     * @warning
     * Applications must implement their own retention,
     * relocation, and cleanup policies after success.
     *
     * @see MultipartOptions::storage_directory
     */
    std::string path;

    /**
     * @brief Size of the uploaded file in bytes.
     *
     * @details
     * Records the size associated with the stored
     * uploaded file.
     *
     * Defaults to zero.
     *
     * @see MultipartOptions::max_part_bytes
     */
    std::uint64_t size{};
  };

  /**
   * @brief Contains the fields and files of a parsed multipart form.
   *
   * @details
   * MultipartForm represents the result of successfully
   * processing a multipart/form-data request body.
   *
   * Text fields and uploaded files are stored in
   * separate collections.
   *
   * The field collection uses a vector of pairs,
   * allowing multiple entries to have the same name.
   *
   * The file collection contains MultipartFile records
   * describing uploaded files stored on disk.
   *
   * @par File lifetime
   * Successfully parsed uploaded files are owned
   * by the caller.
   *
   * Destroying the MultipartForm value does not itself
   * express a filesystem cleanup policy.
   *
   * @see MultipartFile
   * @see parse_multipart()
   */
  struct MultipartForm
  {
    /**
     * @brief Collection of multipart text fields.
     *
     * @details
     * Each entry contains a field name and its
     * associated text value.
     *
     * A vector of pairs permits repeated field names,
     * unlike a map requiring unique keys.
     *
     * Application code may inspect individual entries
     * or process repeated fields according to its
     * own validation rules.
     *
     * @note
     * Field names and values originate from untrusted
     * client input.
     */
    std::vector<std::pair<std::string, std::string>> fields;

    /**
     * @brief Collection of uploaded file descriptors.
     *
     * @details
     * Contains one MultipartFile record for each
     * successfully stored uploaded file.
     *
     * Each record identifies its form field, original
     * filename, declared content type, storage path,
     * and recorded size.
     *
     * @warning
     * Applications are responsible for managing
     * stored files after successful parsing.
     *
     * @see MultipartFile
     */
    std::vector<MultipartFile> files;
  };

  /**
   * @brief Parses one streaming multipart/form-data request body.
   *
   * @details
   * Consumes a streaming HTTP request body and attempts
   * to interpret its contents as multipart form data.
   *
   * The parser uses the supplied MultipartOptions to
   * control storage and resource limits.
   *
   * On success, it returns a MultipartForm containing
   * the parsed text fields and stored file metadata.
   *
   * The request body is consumed by this operation.
   *
   * @param request
   *   Request whose streaming body is to be parsed.
   *
   *   The request must provide the streaming body
   *   facilities required by multipart processing.
   *
   * @param options
   *   Multipart parsing configuration, including
   *   resource limits and upload storage settings.
   *
   *   Defaults to a default-constructed MultipartOptions.
   *
   * @return
   *   A vix::Result containing MultipartForm on success,
   *   or a Vix error when parsing fails.
   *
   * @par Error categories
   * The multipart interface defines error identities for:
   *
   * - malformed_multipart:
   *   Invalid or malformed multipart input.
   *
   * - multipart_limit_exceeded:
   *   Multipart data exceeding configured limits.
   *
   * Other failures may originate from request-body
   * operations or filesystem access.
   *
   * @par File cleanup
   * Files created during parsing do not survive
   * a failed parse.
   *
   * After successful parsing, responsibility for
   * stored files belongs to the caller.
   *
   * @par Example
   * @code{.cpp}
   * rix::MultipartOptions options;
   * options.storage_directory = "/var/lib/myapp/uploads";
   *
   * auto result = rix::parse_multipart(request, options);
   *
   * if (!result)
   * {
   *   // Handle the parsing error.
   *   return;
   * }
   *
   * auto form = result.take();
   *
   * for (const auto &field : form.fields)
   * {
   *   // Inspect and validate the submitted text field.
   * }
   *
   * for (const auto &file : form.files)
   * {
   *   // Validate and process the stored file.
   *   // The application owns its subsequent cleanup.
   * }
   * @endcode
   *
   * @warning
   * Never trust client-supplied filenames, declared
   * content types, or form field values.
   *
   * Parsing successfully does not establish that
   * uploaded content is safe for the application.
   *
   * @note
   * This function consumes the request body. Callers
   * must not assume that the same body can be parsed
   * again after consumption.
   *
   * @see Request
   * @see MultipartOptions
   * @see MultipartForm
   * @see malformed_multipart
   * @see multipart_limit_exceeded
   */
  [[nodiscard]]
  vix::Result<MultipartForm> parse_multipart(
      Request &,
      const MultipartOptions & = {});

} // namespace rix

#endif // RIX_MULTIPART_HPP
