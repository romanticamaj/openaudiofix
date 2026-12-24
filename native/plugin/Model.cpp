#include "Model.h"

#include <juce_cryptography/juce_cryptography.h>

#include "Studio.h"

namespace afix {

const char* const ModelStore::modelHash = "9687034cef336f12192a65e4ac8e37ac8820e2f683728e7107326a9680c7b080";
const char* const ModelStore::modelName = "mossformer2_se_48k.onnx";
const char* const ModelStore::archiveName = "OpenAudioFix-Voice-background-repair-model.zip";

namespace {

const char* const archivePart = "model-download.part";
const char* const modelPart = "mossformer2_se_48k.onnx.part";
const char* const licenceName = "MOSSFORMER2-LICENSE.txt";
// The archive is about 206 MB. More than this is not the archive.
constexpr juce::int64 archiveLimit = 400LL * 1024 * 1024;
// The archive and the extracted model sit side by side for a moment.
constexpr juce::int64 spaceNeeded = 500LL * 1024 * 1024;
constexpr juce::int64 licenceLimit = 1024 * 1024;

juce::String given(const char* name)
{
    return juce::SystemStats::getEnvironmentVariable(name, {});
}

juce::String hashOf(const juce::File& file)
{
    juce::MemoryMappedFile mapped(file, juce::MemoryMappedFile::readOnly);
    if (mapped.getData() != nullptr && static_cast<juce::int64>(mapped.getSize()) == file.getSize())
        return juce::SHA256(mapped.getData(), mapped.getSize()).toHexString();
    juce::FileInputStream stream(file);
    if (!stream.openedOk())
        return {};
    juce::BufferedInputStream buffered(stream, 1 << 20);
    return juce::SHA256(buffered).toHexString();
}

} // namespace

juce::File ModelStore::userFolder()
{
    return Studio::folder().getSiblingFile("models");
}

juce::File ModelStore::sharedFolder()
{
    const auto shared = given("AFIX_VOICE_SHARED");
    if (shared.isNotEmpty())
        return juce::File(shared);
    // A test that moves the data folder must never see a model installed on this computer.
    if (given("AFIX_VOICE_DATA").isNotEmpty())
        return Studio::folder().getSiblingFile("shared-models");
   #if JUCE_WINDOWS
    const auto data = juce::File::getSpecialLocation(juce::File::commonApplicationDataDirectory);
   #elif JUCE_MAC
    const juce::File data("/Library/Application Support");
   #else
    const juce::File data("/usr/local/share");
   #endif
    return data.getChildFile("OpenAudioFix").getChildFile("Voice").getChildFile("models");
}

juce::String ModelStore::downloadAddress()
{
    const auto other = given("AFIX_VOICE_MODEL_URL");
    if (other.isNotEmpty())
        return other;
    return juce::String("https://github.com/romanticamaj/openaudiofix/releases/download/plugin-v")
         + AFIX_VOICE_VERSION + "/" + archiveName;
}

ModelStore::ModelStore() : juce::Thread("OpenAudioFix model")
{
    startThread(juce::Thread::Priority::low);
}

ModelStore::~ModelStore()
{
    cancelled.store(true);
    signalThreadShouldExit();
    {
        const juce::ScopedLock hold(lock);
        if (connection != nullptr)
            connection->cancel();
    }
    notify();
    stopThread(15000);
}

ModelStore::Status ModelStore::status()
{
    const juce::ScopedLock hold(lock);
    const auto now = juce::Time::getMillisecondCounter();
    if (current.state != State::downloading && (!scanned || now - scannedAt >= 1000))
    {
        scan();
        scanned = true;
        scannedAt = now;
        if (!unchecked.isEmpty())
            notify();
    }
    auto s = current;
    s.progress = s.state == State::downloading ? fetched.load() : 0.0f;
    return s;
}

// Under lock.
void ModelStore::scan()
{
    unchecked.clearQuick();
    const auto named = given("AFIX_VOICE_MODEL");
    current.named = named.isNotEmpty();
    if (current.named)
    {
        current.file = juce::File(named);
        current.state = current.file.existsAsFile() ? State::ready : State::missing;
        return;
    }
    bool damaged = false;
    for (const auto& folder : { userFolder(), sharedFolder() })
    {
        const auto file = folder.getChildFile(modelName);
        if (!file.existsAsFile())
            continue;
        const auto verdict = file.getSize() == modelBytes ? verdictOf(file) : Verdict::bad;
        if (verdict == Verdict::bad)
        {
            damaged = true;
            continue;
        }
        if (verdict == Verdict::unknown)
            unchecked.add(file);
        current.file = file;
        current.state = State::ready;
        return;
    }
    current.file = userFolder().getChildFile(modelName);
    current.state = damaged ? State::damaged : State::missing;
}

// Under lock.
ModelStore::Verdict ModelStore::verdictOf(const juce::File& file)
{
    const auto found = seen.find(file.getFullPathName());
    if (found == seen.end() || found->second.size != file.getSize()
        || found->second.time != file.getLastModificationTime().toMilliseconds())
        return Verdict::unknown;
    return found->second.verdict;
}

void ModelStore::remember(const juce::File& file, Verdict verdict)
{
    const juce::ScopedLock hold(lock);
    seen[file.getFullPathName()] = { file.getSize(), file.getLastModificationTime().toMilliseconds(), verdict };
    scanned = false;
}

bool ModelStore::verified(const juce::File& file)
{
    if (!file.existsAsFile())
        return false;
    if (given("AFIX_VOICE_MODEL").isNotEmpty() && file == juce::File(given("AFIX_VOICE_MODEL")))
        return true;
    if (file.getSize() != modelBytes)
        return false;
    Verdict verdict;
    {
        const juce::ScopedLock hold(lock);
        verdict = verdictOf(file);
    }
    if (verdict == Verdict::unknown)
    {
        verdict = hashOf(file) == modelHash ? Verdict::good : Verdict::bad;
        remember(file, verdict);
    }
    return verdict == Verdict::good;
}

ModelStore::Bytes ModelStore::load(const juce::File& file, bool& named)
{
    const auto own = given("AFIX_VOICE_MODEL");
    named = own.isNotEmpty() && file == juce::File(own);
    if (named)
        return {};
    juce::FileInputStream in(file);
    if (!in.openedOk() || in.getTotalLength() != modelBytes)
        return {};
    auto bytes = std::make_shared<std::vector<unsigned char>>(static_cast<size_t>(modelBytes));
    const bool whole = in.read(bytes->data(), static_cast<int>(modelBytes)) == static_cast<int>(modelBytes);
    const bool good = whole && juce::SHA256(bytes->data(), bytes->size()).toHexString() == modelHash;
    if (whole)
        remember(file, good ? Verdict::good : Verdict::bad);
    return good ? Bytes(std::move(bytes)) : Bytes();
}

void ModelStore::download()
{
    {
        const juce::ScopedLock hold(lock);
        if (current.state == State::downloading || current.state == State::ready || current.named)
            return;
        current.state = State::downloading;
        current.failure = Failure::none;
        current.file = userFolder().getChildFile(modelName);
    }
    fetched.store(0);
    cancelled.store(false);
    wanted.store(true);
    notify();
}

void ModelStore::cancel()
{
    cancelled.store(true);
    const juce::ScopedLock hold(lock);
    if (connection != nullptr)
        connection->cancel();
}

void ModelStore::run()
{
    while (!threadShouldExit())
    {
        if (wanted.exchange(false))
            finish(fetch());
        juce::Array<juce::File> files;
        {
            const juce::ScopedLock hold(lock);
            files.swapWith(unchecked);
        }
        for (const auto& file : files)
            if (!threadShouldExit())
                verified(file);
        if (!wanted.load())
            wait(-1);
    }
}

void ModelStore::finish(Failure failure)
{
    const auto folder = userFolder();
    folder.getChildFile(archivePart).deleteFile();
    folder.getChildFile(modelPart).deleteFile();
    const juce::ScopedLock hold(lock);
    current.failure = failure;
    current.state = State::missing;
    scan();
    scanned = true;
    scannedAt = juce::Time::getMillisecondCounter();
}

// Worker thread. Downloads the archive, takes the model out of it and puts it in place only when
// it is the published file. A cancelled download reports no failure.
ModelStore::Failure ModelStore::fetch()
{
    const auto stopped = [this] { return cancelled.load() || threadShouldExit(); };
    const auto folder = userFolder();
    if (!folder.createDirectory().wasOk())
        return Failure::storage;
    const auto archive = folder.getChildFile(archivePart);
    const auto extracted = folder.getChildFile(modelPart);
    archive.deleteFile();
    extracted.deleteFile();
    const auto space = folder.getBytesFreeOnVolume();
    if (space > 0 && space < spaceNeeded)
        return Failure::storage;

    juce::int64 received = 0;
    {
        auto web = std::make_unique<juce::WebInputStream>(juce::URL(downloadAddress()), false);
        web->withExtraHeaders("User-Agent: OpenAudioFix-Voice/" AFIX_VOICE_VERSION "\r\n")
            .withConnectionTimeout(20000)
            .withNumRedirectsToFollow(8);
        auto* stream = web.get();
        {
            const juce::ScopedLock hold(lock);
            connection = std::move(web);
        }
        struct Release
        {
            ModelStore& store;
            ~Release()
            {
                std::unique_ptr<juce::WebInputStream> old;
                const juce::ScopedLock hold(store.lock);
                old = std::move(store.connection);
            }
        } release { *this };

        if (stopped())
            return Failure::none;
        if (!stream->connect(nullptr) || stream->isError() || stream->getStatusCode() != 200)
            return stopped() ? Failure::none : Failure::network;
        const auto total = stream->getTotalLength();
        if (total > archiveLimit)
            return Failure::damaged;
        juce::FileOutputStream out(archive);
        if (!out.openedOk())
            return Failure::storage;
        juce::HeapBlock<char> block(1 << 16);
        while (true)
        {
            if (stopped())
                return Failure::none;
            const int count = stream->read(block, 1 << 16);
            if (count < 0 || stream->isError())
                return stopped() ? Failure::none : Failure::network;
            if (count == 0)
            {
                if (stream->isExhausted())
                    break;
                juce::Thread::sleep(5);
                continue;
            }
            received += count;
            if (received > archiveLimit)
                return Failure::damaged;
            if (!out.write(block, static_cast<size_t>(count)))
                return Failure::storage;
            // The transfer is nine tenths of the work, unpacking and checking the rest.
            const auto whole = total > 0 ? total : static_cast<juce::int64>(206102084);
            fetched.store(0.9f * juce::jmin(1.0f, static_cast<float>(received) / static_cast<float>(whole)));
        }
        // Some systems end a cancelled transfer like a finished one.
        if (stopped())
            return Failure::none;
        out.flush();
        if (out.getStatus().failed())
            return Failure::storage;
        if (total > 0 && received != total)
            return Failure::network;
    }

    juce::MemoryBlock licenceText;
    {
        juce::ZipFile zip(archive);
        const auto* entry = zip.getEntry(modelName);
        if (entry == nullptr || entry->uncompressedSize != modelBytes)
            return Failure::damaged;
        std::unique_ptr<juce::InputStream> in(zip.createStreamForEntry(*entry));
        juce::FileOutputStream out(extracted);
        if (in == nullptr)
            return Failure::damaged;
        if (!out.openedOk())
            return Failure::storage;
        juce::HeapBlock<char> block(1 << 16);
        juce::int64 written = 0;
        while (written < modelBytes)
        {
            if (stopped())
                return Failure::none;
            const int count = in->read(block, 1 << 16);
            if (count <= 0)
                return Failure::damaged;
            if (!out.write(block, static_cast<size_t>(count)))
                return Failure::storage;
            written += count;
            fetched.store(0.9f + 0.08f * static_cast<float>(written) / static_cast<float>(modelBytes));
        }
        out.flush();
        if (out.getStatus().failed())
            return Failure::storage;
        // Read at most a megabyte, whatever the entry claims, and write it only beside a model that passed.
        if (const auto* licence = zip.getEntry(licenceName))
            if (licence->uncompressedSize > 0 && licence->uncompressedSize < licenceLimit)
                if (std::unique_ptr<juce::InputStream> text { zip.createStreamForEntry(*licence) })
                    text->readIntoMemoryBlock(licenceText, licenceLimit);
    }
    if (stopped())
        return Failure::none;
    if (hashOf(extracted) != modelHash)
        return Failure::damaged;
    if (licenceText.getSize() > 0 && static_cast<juce::int64>(licenceText.getSize()) < licenceLimit)
        folder.getChildFile(licenceName).replaceWithData(licenceText.getData(), licenceText.getSize());
    const auto target = folder.getChildFile(modelName);
    target.deleteFile();
    if (!extracted.moveFileTo(target))
        return Failure::storage;
    remember(target, Verdict::good);
    fetched.store(1.0f);
    return Failure::none;
}

} // namespace afix
