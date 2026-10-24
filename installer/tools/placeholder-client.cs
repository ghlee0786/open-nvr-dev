// 자리 표시 nvr-client.exe — 실제 클라이언트가 아직 빌드되지 않았을 때 설치 관리자 컴파일 · 설치 시험에만 쓴다.
// 어떤 옵션도 지원하지 않는 판처럼 동작한다: 사용법을 출력하고 종료 코드 2 를 낸다.
public static class Program
{
    public static int Main(string[] args)
    {
        System.Console.Error.WriteLine("Open NVR Client placeholder (not a product build)");
        System.Console.Error.WriteLine("usage: nvr-client");
        return 2;
    }
}
