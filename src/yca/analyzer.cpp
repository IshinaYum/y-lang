// analyzer.cpp : 公開 API の実装
#include "pch.h"
#include "yca.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>

#include "builtin.h"
#include "library.h"
#include "lexer.h"
#include "metadata.h"
#include "parser.h"
#include "semantic.h"

namespace yca {
namespace {

/// <summary>処理を実行し、例外を Status に変換する。例外を DLL の外に出さないために使う。</summary>
template <typename Function>
Status guarded(Function&& function) noexcept
{
	try {
		return function();
	} catch (const NestingTooDeepError&) {
		return Status::NestingTooDeep;
	} catch (const std::bad_alloc&) {
		return Status::OutOfMemory;
	} catch (...) {
		return Status::InternalError;
	}
}

/// <summary>1 つのソースと、その解析結果。</summary>
struct Source {
	/// <summary>名前（診断の表示用）。</summary>
	std::string name;
	/// <summary>内容。</summary>
	std::string text;
	/// <summary>エラーと警告。</summary>
	SourceErrors errors;
	/// <summary>公開するトークン。</summary>
	std::vector<Token> tokens;
	/// <summary>構文木。</summary>
	Ast ast;
	/// <summary>構文木を文字列にしたもの。最初に要求されたときに作る。</summary>
	mutable std::optional<std::string> astDump;
};

/// <summary>IResult の実装。</summary>
class Result final : public IResult {
public:
	/// <summary>解析対象のソースと、参照する DLL と、組み込みの例外クラスと、標準ライブラリを指定して作る。</summary>
	Result(const std::vector<Source>& sources, const std::vector<Reference>& references, const Source& builtin, const std::vector<Source>& libraries)
		: sources_(sources), references_(references), builtin_(builtin), libraries_(libraries)
	{
	}

	/// <summary>解析の後で、ソースごとのエラーと警告から、公開する診断の一覧を作る。</summary>
	void complete(AnalysisStage stage)
	{
		diagnostics_.clear();
		stage_ = stage;
		for (size_t i = 0; i < sources_.size(); ++i) {
			for (const SourceError& error : sources_[i].errors) {
				diagnostics_.push_back({
					static_cast<uint32_t>(i),
					static_cast<uint32_t>(error.code),
					isWarning(error.code) ? Severity::Warning : Severity::Error,
					error.position.line,
					error.position.column,
					static_cast<uint32_t>(error.message.size()),
					error.message.data(),
				});
			}
		}
	}

	/// <summary>IResult::getDiagnostics の実装。</summary>
	Status getDiagnostics(const Diagnostic** diagnostics, uint32_t* count) const noexcept override
	{
		if (!diagnostics || !count) return Status::InvalidArgument;
		*diagnostics = diagnostics_.data();
		*count = static_cast<uint32_t>(diagnostics_.size());
		return Status::Ok;
	}

	/// <summary>IResult::getTokens の実装。</summary>
	Status getTokens(uint32_t sourceIndex, const Token** tokens, uint32_t* count) const noexcept override
	{
		if (!tokens || !count || sourceIndex >= sources_.size()) return Status::InvalidArgument;
		*tokens = sources_[sourceIndex].tokens.data();
		*count = static_cast<uint32_t>(sources_[sourceIndex].tokens.size());
		return Status::Ok;
	}

	/// <summary>IResult::getAstDump の実装。</summary>
	Status getAstDump(uint32_t sourceIndex, const char** text, uint64_t* length) const noexcept override
	{
		if (!text || !length || sourceIndex >= sources_.size()) return Status::InvalidArgument;
		return guarded([&] {
			const Source& source = sources_[sourceIndex];
			if (!source.astDump) source.astDump = source.ast.dump();
			*text = source.astDump->data();
			*length = source.astDump->size();
			return Status::Ok;
		});
	}

	/// <summary>IResult::getCompletedStage の実装。</summary>
	AnalysisStage getCompletedStage() const noexcept override
	{
		return stage_;
	}

	/// <summary>IResult::getRoot の実装。</summary>
	Status getRoot(uint32_t sourceIndex, const INode** root) const noexcept override
	{
		if (!root || sourceIndex >= sources_.size()) return Status::InvalidArgument;
		*root = nullptr;
		if (stage_ != AnalysisStage::Semantic) return Status::InvalidState;
		*root = sources_[sourceIndex].ast.root;
		return Status::Ok;
	}

	/// <summary>IResult::getReferenceRoot の実装。</summary>
	Status getReferenceRoot(uint32_t referenceIndex, const INode** root) const noexcept override
	{
		if (!root || referenceIndex >= references_.size()) return Status::InvalidArgument;
		*root = nullptr;
		if (stage_ != AnalysisStage::Semantic) return Status::InvalidState;
		*root = references_[referenceIndex].ast.root;
		return Status::Ok;
	}

	/// <summary>IResult::getBuiltinRoot の実装。</summary>
	Status getBuiltinRoot(const INode** root) const noexcept override
	{
		if (!root) return Status::InvalidArgument;
		*root = nullptr;
		if (stage_ != AnalysisStage::Semantic) return Status::InvalidState;
		*root = builtin_.ast.root;
		return Status::Ok;
	}

	/// <summary>IResult::getLibraryCount の実装。</summary>
	uint32_t getLibraryCount() const noexcept override
	{
		return static_cast<uint32_t>(libraries_.size());
	}

	/// <summary>IResult::getLibraryRoot の実装。</summary>
	Status getLibraryRoot(uint32_t libraryIndex, const INode** root) const noexcept override
	{
		if (!root || libraryIndex >= libraries_.size()) return Status::InvalidArgument;
		*root = nullptr;
		if (stage_ != AnalysisStage::Semantic) return Status::InvalidState;
		*root = libraries_[libraryIndex].ast.root;
		return Status::Ok;
	}

private:
	const std::vector<Source>& sources_;
	const std::vector<Reference>& references_;
	const Source& builtin_;
	const std::vector<Source>& libraries_;
	std::vector<Diagnostic> diagnostics_;
	AnalysisStage stage_ = AnalysisStage::Syntax;
};

/// <summary>IAnalyzer の実装。</summary>
class Analyzer final : public IEditableAnalyzer {
public:
	/// <summary>解析の指定を渡して作る。</summary>
	explicit Analyzer(const Options& options) : options_(options), result_(sources_, references_, builtin_, libraries_)
	{
		builtin_.text = builtinSource;
		for (const std::string_view text : librarySources) libraries_.emplace_back().text = text;
	}

	/// <summary>IAnalyzer::release の実装。</summary>
	void release() noexcept override
	{
		delete this;
	}

	/// <summary>IAnalyzer::addSource の実装。</summary>
	Status addSource(const char* name, uint32_t nameLength, const char* text, uint32_t textLength) noexcept override
	{
		if ((!name && nameLength != 0) || (!text && textLength != 0)) return Status::InvalidArgument;
		if (analyzed_) return Status::InvalidState;
		return guarded([&] {
			Source source;
			if (nameLength != 0) source.name.assign(name, nameLength);
			if (textLength != 0) source.text.assign(text, textLength);
			sources_.push_back(std::move(source));
			return Status::Ok;
		});
	}

	/// <summary>IAnalyzer::analyze の実装。</summary>
	Status analyze(const IResult** result) noexcept override
	{
		if (!result) return Status::InvalidArgument;
		*result = nullptr;
		if (analyzed_) return Status::InvalidState;
		analyzed_ = true;
		return guarded([&] {
			for (Source& source : sources_) {
				analyzeSource(source);
			}
			result_.complete(analyzeAllSemantics());
			*result = &result_;
			return Status::Ok;
		});
	}

	/// <summary>IEditableAnalyzer::appendSource の実装。</summary>
	Status appendSource(const char* name, uint32_t nameLength, const char* text, uint32_t textLength) noexcept override
	{
		if ((!name && nameLength != 0) || (!text && textLength != 0)) return Status::InvalidArgument;
		return guarded([&] {
			Source source;
			if (nameLength != 0) source.name.assign(name, nameLength);
			if (textLength != 0) source.text.assign(text, textLength);
			sources_.push_back(std::move(source));
			return Status::Ok;
		});
	}

	/// <summary>IEditableAnalyzer::updateSource の実装。</summary>
	Status updateSource(uint32_t sourceIndex, const char* text, uint32_t textLength) noexcept override
	{
		if (sourceIndex >= sources_.size() || (!text && textLength != 0)) return Status::InvalidArgument;
		return guarded([&] {
			std::string replacement;
			if (textLength != 0) replacement.assign(text, textLength);
			sources_[sourceIndex].text.swap(replacement);
			return Status::Ok;
		});
	}

	/// <summary>IEditableAnalyzer::removeSource の実装。</summary>
	Status removeSource(uint32_t sourceIndex) noexcept override
	{
		if (sourceIndex >= sources_.size()) return Status::InvalidArgument;
		sources_.erase(sources_.begin() + sourceIndex);
		return Status::Ok;
	}

	/// <summary>IEditableAnalyzer::reanalyze の実装。</summary>
	Status reanalyze(const IResult** result) noexcept override
	{
		if (!result) return Status::InvalidArgument;
		*result = nullptr;
		if (!analyzed_) return analyze(result);
		return guarded([&] {
			for (Source& source : sources_) {
				source.errors.clear();
				source.tokens.clear();
				source.ast = Ast{};
				source.astDump.reset();
				analyzeSource(source);
			}
			// 前の解析で書き込んだ型は、前のソースの宣言を指すことがある
			builtin_.tokens.clear();
			builtin_.ast = Ast{};
			for (Source& library : libraries_) {
				library.tokens.clear();
				library.ast = Ast{};
			}
			result_.complete(analyzeAllSemantics());
			*result = &result_;
			return Status::Ok;
		});
	}

	/// <summary>IAnalyzer::addReference の実装。</summary>
	Status addReference(const char* name, uint32_t nameLength, const void* metadata, uint32_t metadataLength) noexcept override
	{
		if ((!name && nameLength != 0) || (!metadata && metadataLength != 0)) return Status::InvalidArgument;
		if (analyzed_) return Status::InvalidState;
		conflict_.reset();
		return guarded([&] {
			Reference reference;
			const Status status = readMetadata({ name, nameLength }, { static_cast<const char*>(metadata), metadataLength }, reference);
			if (status != Status::Ok) return status;
			conflict_ = findConflict(reference);
			if (conflict_) return Status::AbiMismatch;
			references_.push_back(std::move(reference));
			return Status::Ok;
		});
	}

	/// <summary>ycaGetAbiConflict の実装。</summary>
	Status getAbiConflict(AbiConflict& conflict) const noexcept
	{
		if (!conflict_) return Status::InvalidState;
		conflict = { conflict_->library.c_str(), conflict_->firstUser.c_str(), conflict_->firstId.c_str(), conflict_->secondUser.c_str(), conflict_->secondId.c_str() };
		return Status::Ok;
	}

private:
	/// <summary>ABI ID が合わない DLL の組。項目の意味は AbiConflict と同じ。</summary>
	struct Conflict {
		/// <summary>ABI ID が合わない DLL のファイル名。</summary>
		std::string library;
		/// <summary>先に追加した側の DLL のファイル名。</summary>
		std::string firstUser;
		/// <summary>先に追加した側の ABI ID。</summary>
		std::string firstId;
		/// <summary>追加できなかった側の DLL のファイル名。</summary>
		std::string secondUser;
		/// <summary>追加できなかった側の ABI ID。</summary>
		std::string secondId;
	};

	/// <summary>これから追加する DLL と、追加済みの DLL の ABI ID を比べる。合わない組が無い場合は空。</summary>
	std::optional<Conflict> findConflict(const Reference& added) const
	{
		const Node& second = *added.ast.root;
		for (const Reference& reference : references_) {
			const Node& first = *reference.ast.root;
			for (const UsedAbi& used : added.usedAbis) {
				// 追加済みの DLL を、追加する DLL が使っている場合
				if (isSameLibrary(used.library, first.text) && used.id != first.detail) {
					return Conflict{ std::string(first.text), std::string(first.text), first.detail, std::string(second.text), used.id };
				}
				// 両方が、同じ DLL を使っている場合
				for (const UsedAbi& other : reference.usedAbis) {
					if (isSameLibrary(used.library, other.library) && used.id != other.id) {
						return Conflict{ other.library, std::string(first.text), other.id, std::string(second.text), used.id };
					}
				}
			}
			// 追加する DLL を、追加済みの DLL が使っている場合
			for (const UsedAbi& other : reference.usedAbis) {
				if (isSameLibrary(other.library, second.text) && other.id != second.detail) {
					return Conflict{ std::string(second.text), std::string(first.text), other.id, std::string(second.text), second.detail };
				}
			}
		}
		return std::nullopt;
	}

	/// <summary>1 つのソースの字句解析と構文解析を行う。</summary>
	void analyzeSource(Source& source) const
	{
		if (!validateUtf8(source.text, source.errors)) return;
		LexResult tokens = tokenize(source.text, options_.stringNewline, source.errors);
		source.ast = parse(tokens, source.errors);
		source.tokens = std::move(tokens.publicTokens);
		sortErrors(source.errors);
	}

	/// <summary>標準ライブラリのソースの字句解析と構文解析を行い、内部で使うパッケージの名前を、利用者のソースに書けないものに変える。</summary>
	void analyzeLibrary(Source& source) const
	{
		analyzeSource(source);
		for (Node* node : source.ast.root->children) {
			const bool isPackage = node->kind == NodeKind::PackageDeclaration || node->kind == NodeKind::UsingDeclaration;
			if (isPackage && node->text == libraryPackageAlias) node->text = libraryPackage;
		}
	}

	/// <summary>エラーと警告を位置の順に並べる。</summary>
	static void sortErrors(SourceErrors& errors)
	{
		std::stable_sort(errors.begin(), errors.end(), [](const SourceError& left, const SourceError& right) {
			return left.position.offset < right.position.offset;
		});
	}

	/// <summary>必要な場合に、コンパイル単位全体の意味解析を行う。</summary>
	/// <returns>解析が終わった段階。</returns>
	AnalysisStage analyzeAllSemantics()
	{
		// UTF-8 として正しくないソースは、構文木が無い
		if (std::any_of(sources_.begin(), sources_.end(), [](const Source& source) { return !source.ast.root; })) {
			return AnalysisStage::Syntax;
		}
		const bool hasErrors = std::any_of(sources_.begin(), sources_.end(), [](const Source& source) { return !source.errors.empty(); });
		if (hasErrors && options_.continueOnSyntaxError == 0) return AnalysisStage::Syntax;

		analyzeSource(builtin_);
		for (Source& library : libraries_) analyzeLibrary(library);
		// 誤った構文木から出た意味エラーは信頼できないので、別の場所に記録して捨てる
		std::vector<SourceErrors> discarded(sources_.size());
		std::vector<SemanticSource> targets;
		for (size_t i = 0; i < sources_.size(); ++i) {
			Source& source = sources_[i];
			targets.push_back({ source.ast, source.tokens, hasErrors ? discarded[i] : source.errors });
		}
		for (Source& library : libraries_) targets.push_back({ library.ast, library.tokens, library.errors, true });
		targets.push_back({ builtin_.ast, builtin_.tokens, builtin_.errors, true });
		analyzeSemantics(targets, references_, options_);
		// 組み込みクラスの誤りは、利用者には直せない
		if (!builtin_.errors.empty()) throw std::logic_error("組み込みクラスの解析に失敗しました");
		for (const Source& library : libraries_) {
			if (!library.errors.empty()) throw std::logic_error("標準ライブラリの解析に失敗しました");
		}
		if (hasErrors) return AnalysisStage::Syntax;
		for (Source& source : sources_) {
			sortErrors(source.errors);
		}
		return AnalysisStage::Semantic;
	}

	Options options_;
	std::vector<Source> sources_;
	std::vector<Reference> references_;
	std::optional<Conflict> conflict_; // 直前の addReference で見つかった、ABI ID が合わない組
	Source builtin_; // 組み込みの例外クラス
	std::vector<Source> libraries_; // 標準ライブラリ
	Result result_;
	bool analyzed_ = false;
};

/// <summary>解析の指定の値が、定義された範囲にあるかどうかを返す。</summary>
bool isValid(const Options& options)
{
	return options.intType <= IntType::Int64
		&& options.charType <= CharType::Char32
		&& options.stringType <= StringType::String32
		&& options.stringNewline <= StringNewline::CrLf;
}

} // namespace
} // namespace yca

yca::Status ycaCreateAnalyzer(uint32_t apiVersion, const yca::Options* options, yca::IAnalyzer** analyzer) noexcept
{
	if (!analyzer) return yca::Status::InvalidArgument;
	*analyzer = nullptr;
	if (apiVersion != YCA_API_VERSION) return yca::Status::UnsupportedVersion;
	// requireEntrypoint が無い構造体を渡された場合は、既定値を使う
	if (!options || options->size < offsetof(yca::Options, requireEntrypoint)) return yca::Status::InvalidArgument;
	yca::Options copied;
	std::memcpy(&copied, options, options->size < sizeof(copied) ? options->size : sizeof(copied));
	copied.size = sizeof(copied);
	if (!yca::isValid(copied)) return yca::Status::InvalidArgument;
	return yca::guarded([&] {
		*analyzer = new yca::Analyzer(copied);
		return yca::Status::Ok;
	});
}

yca::Status ycaCreateEditableAnalyzer(uint32_t apiVersion, const yca::Options* options, yca::IEditableAnalyzer** analyzer) noexcept
{
	if (!analyzer) return yca::Status::InvalidArgument;
	*analyzer = nullptr;
	yca::IAnalyzer* created = nullptr;
	const yca::Status status = ycaCreateAnalyzer(apiVersion, options, &created);
	if (status == yca::Status::Ok) *analyzer = static_cast<yca::IEditableAnalyzer*>(created);
	return status;
}

yca::Status ycaGetAbiConflict(const yca::IAnalyzer* analyzer, yca::AbiConflict* conflict) noexcept
{
	if (!analyzer || !conflict) return yca::Status::InvalidArgument;
	return static_cast<const yca::Analyzer*>(analyzer)->getAbiConflict(*conflict);
}
