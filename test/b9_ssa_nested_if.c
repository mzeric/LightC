int main(){
    int a;
    int b;
    int c;
    a = 1;
    b = 2;
    if(a){
        c = 3;
    } else {
        c = 4;
    }
    if(b){
        a = c + 1;
    } else {
        a = c - 1;
    }
    return a;
}