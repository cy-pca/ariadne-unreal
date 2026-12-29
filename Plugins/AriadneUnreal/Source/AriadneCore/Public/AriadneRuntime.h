#pragma once

#include "CoreMinimal.h"
#include "AriadneShim.h"

/** A cvc_ue.dll runtime running one Ariadne document. Used by one thread at a time. */
class ARIADNECORE_API FAriadneRuntime
{
public:
	/**
	 * Load Document (an .ari path, a cvc:// URI) with Args, its network on for the origins in
	 * NetAllow (comma separated; empty: off). Null on failure, with the reason in OutError. What the
	 * document says while it runs goes to LogAriadne.
	 */
	static TUniquePtr<FAriadneRuntime> Open(const FString& Document, const TArray<FString>& Args,
		const FString& NetAllow, FString& OutError);
	~FAriadneRuntime();
	FAriadneRuntime(const FAriadneRuntime&) = delete;
	FAriadneRuntime& operator=(const FAriadneRuntime&) = delete;

	const FAriadneShim& Shim() const { return *ShimPtr; }
	cvc_ue_runtime* Get() const { return Handle; }
	const FString& GetDocument() const { return Document; }
	/** Why the last call that failed did. */
	FString LastError() const;

	/** A document as named on the console: a relative path is the project directory's. */
	static FString ResolveDocument(const FString& Name);
	/** The console variables ariadne.document, ariadne.net_allow and ariadne.fetch_timeout, on the game thread. */
	static FString DefaultDocument();
	static FString NetAllow();
	static float FetchTimeout();

private:
	FAriadneRuntime() = default;

	const FAriadneShim* ShimPtr = nullptr;
	cvc_ue_runtime* Handle = nullptr;
	FString Document;
};
