FROM gcc:latest
WORKDIR /app
COPY . .
RUN mkdir -p data && g++ -O2 -std=c++17 -pthread backend/server.cpp -o server
EXPOSE 10000
CMD ["./server"]
